#pragma once

// Small standard-library-only core for the SDSU Wayfinder C++ port.
// It intentionally keeps the graph schema compatible with the JSON produced
// by the SDSU graph-building workflow.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <queue>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace wayfinder {

inline std::filesystem::path project_root_from_executable(const char* executable) {
    auto directory = std::filesystem::absolute(std::filesystem::path(executable)).lexically_normal().parent_path();
    // .../sdsu-wayfinder/cpp/build[/Release]/program.exe
    if (directory.filename() == "Release" || directory.filename() == "Debug") directory = directory.parent_path();
    return directory.parent_path().parent_path();
}

class Json {
public:
    using array_t = std::vector<Json>;
    using object_t = std::map<std::string, Json>;
    using value_t = std::variant<std::nullptr_t, bool, double, std::string, array_t, object_t>;

    Json() : value_(nullptr) {}
    Json(std::nullptr_t) : value_(nullptr) {}
    Json(bool value) : value_(value) {}
    Json(int value) : value_(static_cast<double>(value)) {}
    Json(std::size_t value) : value_(static_cast<double>(value)) {}
    Json(double value) : value_(value) {}
    Json(const char* value) : value_(std::string(value)) {}
    Json(std::string value) : value_(std::move(value)) {}
    Json(array_t value) : value_(std::move(value)) {}
    Json(object_t value) : value_(std::move(value)) {}

    static Json parse(std::string_view text) {
        struct Parser {
            std::string_view text;
            std::size_t pos = 0;

            void whitespace() {
                while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) ++pos;
            }

            char take() {
                if (pos >= text.size()) throw std::runtime_error("unexpected end of JSON");
                return text[pos++];
            }

            void expect(char expected) {
                if (take() != expected) throw std::runtime_error("invalid JSON punctuation");
            }

            Json value() {
                whitespace();
                if (pos >= text.size()) throw std::runtime_error("missing JSON value");
                switch (text[pos]) {
                    case 'n': return literal("null", Json(nullptr));
                    case 't': return literal("true", Json(true));
                    case 'f': return literal("false", Json(false));
                    case '"': return Json(string());
                    case '[': return array();
                    case '{': return object();
                    default: return number();
                }
            }

            Json literal(std::string_view name, Json result) {
                if (text.substr(pos, name.size()) != name) throw std::runtime_error("invalid JSON literal");
                pos += name.size();
                return result;
            }

            std::string string() {
                expect('"');
                std::string result;
                while (pos < text.size()) {
                    char c = take();
                    if (c == '"') return result;
                    if (c != '\\') {
                        result.push_back(c);
                        continue;
                    }
                    char escaped = take();
                    switch (escaped) {
                        case '"': result.push_back('"'); break;
                        case '\\': result.push_back('\\'); break;
                        case '/': result.push_back('/'); break;
                        case 'b': result.push_back('\b'); break;
                        case 'f': result.push_back('\f'); break;
                        case 'n': result.push_back('\n'); break;
                        case 'r': result.push_back('\r'); break;
                        case 't': result.push_back('\t'); break;
                        case 'u':
                            // The graph labels are UTF-8 in practice. Keep a
                            // readable placeholder for uncommon escaped codepoints.
                            for (int i = 0; i < 4; ++i) take();
                            result.push_back('?');
                            break;
                        default: throw std::runtime_error("invalid JSON escape");
                    }
                }
                throw std::runtime_error("unterminated JSON string");
            }

            Json number() {
                const std::size_t begin = pos;
                if (text[pos] == '-') ++pos;
                while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) ++pos;
                if (pos < text.size() && text[pos] == '.') {
                    ++pos;
                    while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) ++pos;
                }
                if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E')) {
                    ++pos;
                    if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) ++pos;
                    while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) ++pos;
                }
                if (begin == pos) throw std::runtime_error("invalid JSON number");
                return Json(std::stod(std::string(text.substr(begin, pos - begin))));
            }

            Json array() {
                expect('[');
                array_t result;
                whitespace();
                if (pos < text.size() && text[pos] == ']') { ++pos; return Json(std::move(result)); }
                while (true) {
                    result.push_back(value());
                    whitespace();
                    char separator = take();
                    if (separator == ']') break;
                    if (separator != ',') throw std::runtime_error("invalid JSON array");
                }
                return Json(std::move(result));
            }

            Json object() {
                expect('{');
                object_t result;
                whitespace();
                if (pos < text.size() && text[pos] == '}') { ++pos; return Json(std::move(result)); }
                while (true) {
                    whitespace();
                    if (pos >= text.size() || text[pos] != '"') throw std::runtime_error("JSON object key expected");
                    std::string key = string();
                    whitespace();
                    expect(':');
                    result.emplace(std::move(key), value());
                    whitespace();
                    char separator = take();
                    if (separator == '}') break;
                    if (separator != ',') throw std::runtime_error("invalid JSON object");
                }
                return Json(std::move(result));
            }
        };

        Parser parser{text};
        Json result = parser.value();
        parser.whitespace();
        if (parser.pos != text.size()) throw std::runtime_error("trailing JSON data");
        return result;
    }

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(value_); }
    bool is_boolean() const { return std::holds_alternative<bool>(value_); }
    bool is_number() const { return std::holds_alternative<double>(value_); }
    bool is_string() const { return std::holds_alternative<std::string>(value_); }
    bool is_array() const { return std::holds_alternative<array_t>(value_); }
    bool is_object() const { return std::holds_alternative<object_t>(value_); }

    bool boolean(bool fallback = false) const { return is_boolean() ? std::get<bool>(value_) : fallback; }
    double number(double fallback = 0.0) const { return is_number() ? std::get<double>(value_) : fallback; }
    const std::string& string(const std::string& fallback = empty_string()) const {
        return is_string() ? std::get<std::string>(value_) : fallback;
    }
    const array_t& as_array() const { return std::get<array_t>(value_); }
    array_t& as_array() { return std::get<array_t>(value_); }
    const object_t& as_object() const { return std::get<object_t>(value_); }
    object_t& as_object() { return std::get<object_t>(value_); }

    bool contains(const std::string& key) const {
        return is_object() && std::get<object_t>(value_).find(key) != std::get<object_t>(value_).end();
    }
    const Json& get(const std::string& key) const {
        if (!is_object()) return null_json();
        auto it = std::get<object_t>(value_).find(key);
        return it == std::get<object_t>(value_).end() ? null_json() : it->second;
    }
    Json& operator[](const std::string& key) {
        if (!is_object()) value_ = object_t{};
        return std::get<object_t>(value_)[key];
    }
    const Json& operator[](const std::string& key) const { return get(key); }

    std::string dump(int indent = -1, int level = 0) const {
        if (is_null()) return "null";
        if (is_boolean()) return boolean() ? "true" : "false";
        if (is_number()) {
            std::ostringstream out;
            out << std::setprecision(15) << number();
            return out.str();
        }
        if (is_string()) return quote(string());
        const std::string pad = indent >= 0 ? std::string(static_cast<std::size_t>(level * indent), ' ') : "";
        const std::string next_pad = indent >= 0 ? std::string(static_cast<std::size_t>((level + 1) * indent), ' ') : "";
        if (is_array()) {
            const auto& values = as_array();
            if (values.empty()) return "[]";
            std::string out = "[";
            for (std::size_t i = 0; i < values.size(); ++i) {
                if (i) out += ",";
                if (indent >= 0) out += "\n" + next_pad;
                out += values[i].dump(indent, level + 1);
            }
            if (indent >= 0) out += "\n" + pad;
            return out + "]";
        }
        const auto& values = as_object();
        if (values.empty()) return "{}";
        std::string out = "{";
        std::size_t index = 0;
        for (const auto& [key, value] : values) {
            if (index++) out += ",";
            if (indent >= 0) out += "\n" + next_pad;
            out += quote(key) + (indent >= 0 ? ": " : ":") + value.dump(indent, level + 1);
        }
        if (indent >= 0) out += "\n" + pad;
        return out + "}";
    }

private:
    value_t value_;

    static const std::string& empty_string() {
        static const std::string empty;
        return empty;
    }
    static const Json& null_json() {
        static const Json null;
        return null;
    }
    static std::string quote(const std::string& value) {
        std::string out = "\"";
        for (unsigned char c : value) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default: out.push_back(static_cast<char>(c)); break;
            }
        }
        return out + "\"";
    }
};

struct Node {
    std::string id;
    std::string label;
    std::string type;
    std::string parent_building;
    double floor = 0.0;
    double lat = 0.0;
    double lng = 0.0;
    bool has_coordinates = false;
    bool accessible = true;
};

struct Edge {
    int source = -1;
    int target = -1;
    double seconds = 0.0;
    std::string kind;
    bool has_accessible = false;
    bool accessible = true;
    Json raw;
};

struct Route {
    int start = -1;
    int goal = -1;
    double seconds = 0.0;
    bool accessible_mode = false;
    std::vector<int> path;
    int settled = 0;  // nodes taken off the priority queue (search effort)
};

struct ScheduleItem {
    std::string class_name;
    std::string time;
    int minutes = 0;
    int sequence = 0;
};

// A binary search tree ordered by time. It is intentionally a plain BST so
// the schedule feature demonstrates the requested data structure directly.
// A sequence number keeps two classes with the same start time distinct while
// preserving the order in which the user entered them.
class ScheduleBinarySearchTree {
    struct TreeNode {
        ScheduleItem item;
        std::unique_ptr<TreeNode> left;
        std::unique_ptr<TreeNode> right;

        explicit TreeNode(ScheduleItem value) : item(std::move(value)) {}
    };

    std::unique_ptr<TreeNode> root_;
    int next_sequence_ = 0;

    static bool before(const ScheduleItem& left, const ScheduleItem& right) {
        if (left.minutes != right.minutes) return left.minutes < right.minutes;
        return left.sequence < right.sequence;
    }

    static void insert_node(std::unique_ptr<TreeNode>& node, ScheduleItem item) {
        if (!node) {
            node = std::make_unique<TreeNode>(std::move(item));
            return;
        }
        if (before(item, node->item)) insert_node(node->left, std::move(item));
        else insert_node(node->right, std::move(item));
    }

    static const TreeNode* next_node(const TreeNode* node, int current_minutes) {
        const TreeNode* candidate = nullptr;
        while (node) {
            if (node->item.minutes >= current_minutes) {
                candidate = node;
                node = node->left.get();
            } else {
                node = node->right.get();
            }
        }
        return candidate;
    }

    static void ordered_items(const TreeNode* node, std::vector<ScheduleItem>& output) {
        if (!node) return;
        ordered_items(node->left.get(), output);
        output.push_back(node->item);
        ordered_items(node->right.get(), output);
    }

public:
    void insert(ScheduleItem item) {
        item.sequence = next_sequence_++;
        insert_node(root_, std::move(item));
    }

    const ScheduleItem* next_at_or_after(int current_minutes) const {
        const TreeNode* result = next_node(root_.get(), current_minutes);
        return result ? &result->item : nullptr;
    }

    std::vector<ScheduleItem> in_order() const {
        std::vector<ScheduleItem> output;
        ordered_items(root_.get(), output);
        return output;
    }
};

inline int parse_time_of_day(const std::string& value) {
    static const std::regex pattern(R"(^\s*(\d{1,2}):(\d{2})\s*([aApP][mM])?\s*$)");
    std::smatch match;
    if (!std::regex_match(value, match, pattern)) {
        throw std::invalid_argument("Time must use HH:MM or H:MM AM/PM format.");
    }
    int hour = std::stoi(match[1].str());
    const int minute = std::stoi(match[2].str());
    std::string meridiem = match[3].str();
    std::transform(meridiem.begin(), meridiem.end(), meridiem.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (minute > 59) throw std::invalid_argument("Schedule minutes must be between 00 and 59.");
    if (!meridiem.empty()) {
        if (hour < 1 || hour > 12) throw std::invalid_argument("12-hour schedule times must use an hour from 1 to 12.");
        if (meridiem == "pm" && hour != 12) hour += 12;
        if (meridiem == "am" && hour == 12) hour = 0;
    } else if (hour > 23) {
        throw std::invalid_argument("24-hour schedule times must use an hour from 00 to 23.");
    }
    return hour * 60 + minute;
}

inline std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

inline double meters_between(double lat1, double lng1, double lat2, double lng2) {
    constexpr double earth_radius = 6371000.0;
    constexpr double pi = 3.14159265358979323846;
    const double p1 = lat1 * pi / 180.0;
    const double p2 = lat2 * pi / 180.0;
    const double dp = p2 - p1;
    const double dl = (lng2 - lng1) * pi / 180.0;
    const double h = std::sin(dp / 2) * std::sin(dp / 2) + std::cos(p1) * std::cos(p2) * std::sin(dl / 2) * std::sin(dl / 2);
    return 2.0 * earth_radius * std::asin(std::sqrt(std::min(1.0, h)));
}

class Graph {
public:
    void load(const std::string& filename) {
        std::ifstream input(filename, std::ios::binary);
        if (!input) throw std::runtime_error("cannot open graph: " + filename);
        raw_.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        document_ = Json::parse(raw_);
        nodes_.clear();
        node_index_.clear();
        for (const auto& item : document_["nodes"].as_array()) {
            Node node;
            node.id = item["id"].string();
            node.label = item["label"].string();
            node.type = item["type"].string();
            node.parent_building = item["parent_building"].string();
            node.floor = item["floor"].number();
            node.has_coordinates = item["lat"].is_number() && item["lng"].is_number();
            node.lat = item["lat"].number();
            node.lng = item["lng"].number();
            node.accessible = !item.contains("accessible") || item["accessible"].boolean(true);
            node_index_[node.id] = static_cast<int>(nodes_.size());
            nodes_.push_back(std::move(node));
        }
        edges_.clear();
        adjacency_all_.assign(nodes_.size(), {});
        fastest_speed_mps_ = document_["assumptions"]["walking_speed_mps"].number(1.37);
        for (const auto& item : document_["edges"].as_array()) {
            auto source_it = node_index_.find(item["source"].string());
            auto target_it = node_index_.find(item["target"].string());
            if (source_it == node_index_.end() || target_it == node_index_.end()) continue;
            Edge edge;
            edge.source = source_it->second;
            edge.target = target_it->second;
            edge.seconds = item["seconds"].number();
            edge.kind = item["kind"].string();
            edge.has_accessible = item.contains("accessible") && !item["accessible"].is_null();
            edge.accessible = !edge.has_accessible || item["accessible"].boolean(true);
            edge.raw = item;
            const bool touches_terminal = is_terminal_type(nodes_[edge.source].type) || is_terminal_type(nodes_[edge.target].type);
            if (!touches_terminal && edge.seconds > 0 && nodes_[edge.source].has_coordinates && nodes_[edge.target].has_coordinates) {
                fastest_speed_mps_ = std::max(fastest_speed_mps_, meters_between(nodes_[edge.source].lat, nodes_[edge.source].lng, nodes_[edge.target].lat, nodes_[edge.target].lng) / edge.seconds);
            }
            const int index = static_cast<int>(edges_.size());
            edges_.push_back(std::move(edge));
            adjacency_all_[source_it->second].push_back(index);
            adjacency_all_[target_it->second].push_back(index);
        }
        // A building's own node stands for "inside this building": it sits at
        // the building's centre and links to each of its doors. Routes may
        // start or end there but never pass through it, or it would become a
        // shortcut from one door to another. reach_radius_ is how far its
        // farthest door is, which keeps the A* estimate a true lower bound.
        terminal_.assign(nodes_.size(), 0);
        reach_radius_.assign(nodes_.size(), 0.0);
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            if (!is_terminal_type(nodes_[i].type)) continue;
            terminal_[i] = 1;
            for (int edge_index : adjacency_all_[i]) {
                const Edge& edge = edges_[static_cast<std::size_t>(edge_index)];
                const Node& other = nodes_[static_cast<std::size_t>(edge.source == static_cast<int>(i) ? edge.target : edge.source)];
                if (nodes_[i].has_coordinates && other.has_coordinates) {
                    reach_radius_[i] = std::max(reach_radius_[i], meters_between(nodes_[i].lat, nodes_[i].lng, other.lat, other.lng));
                } else {
                    reach_radius_[i] = std::numeric_limits<double>::infinity();  // unknown: no estimate
                }
            }
        }
        main_component_[0] = largest_component(false);
        main_component_[1] = largest_component(true);

        // Compact per-mode adjacency lists for the routing inner loop: only
        // the edges allowed in that mode, stored as (neighbour, seconds).
        for (int mode = 0; mode < 2; ++mode) {
            arcs_[mode].assign(nodes_.size(), {});
            for (const Edge& edge : edges_) {
                if (!edge_allowed(edge, mode == 1)) continue;
                arcs_[mode][static_cast<std::size_t>(edge.source)].push_back({edge.target, edge.seconds});
                arcs_[mode][static_cast<std::size_t>(edge.target)].push_back({edge.source, edge.seconds});
            }
        }

        // Flat (x, y) metres around the campus' mean latitude, so the A*
        // heuristic needs no trigonometry per call.
        double lat_sum = 0.0;
        int with_coordinates = 0;
        for (const Node& node : nodes_) if (node.has_coordinates) { lat_sum += node.lat; ++with_coordinates; }
        const double reference_lat = with_coordinates ? lat_sum / with_coordinates : 0.0;
        constexpr double pi = 3.14159265358979323846;
        constexpr double earth_radius = 6371000.0;
        const double x_scale = std::cos(reference_lat * pi / 180.0) * pi / 180.0 * earth_radius;
        const double y_scale = pi / 180.0 * earth_radius;
        x_.assign(nodes_.size(), 0.0);
        y_.assign(nodes_.size(), 0.0);
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            x_[i] = nodes_[i].lng * x_scale;
            y_[i] = nodes_[i].lat * y_scale;
        }
    }

    // True when the node is on the main (largest) connected piece of the graph
    // for that mode. A few mapped walkway pieces are not joined to the rest of
    // campus; a GPS point must never be snapped onto one of them, or no route
    // could ever leave it.
    bool in_main_component(int node, bool accessible_mode) const {
        const auto& flags = main_component_[accessible_mode ? 1 : 0];
        return node >= 0 && static_cast<std::size_t>(node) < flags.size() && flags[static_cast<std::size_t>(node)];
    }

    // Snap a GPS point to the closest walkway node that routes can leave from.
    int snap(double lat, double lng, bool accessible_mode, bool paths_only = false) const {
        int best = -1;
        double best_distance = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            const Node& node = nodes_[i];
            const bool type_ok = node.type == "outdoor_path"
                || (!paths_only && (node.type == "entrance" || node.type == "entrance_anchor"));
            if (!type_ok || !node.has_coordinates || (accessible_mode && !node.accessible)) continue;
            if (!in_main_component(static_cast<int>(i), accessible_mode)) continue;
            const double distance = meters_between(lat, lng, node.lat, node.lng);
            if (distance < best_distance) { best_distance = distance; best = static_cast<int>(i); }
        }
        return best;
    }

    const Json& document() const { return document_; }
    const std::string& raw() const { return raw_; }
    const std::vector<Node>& nodes() const { return nodes_; }
    const std::vector<Edge>& edges() const { return edges_; }
    const Node& node(int index) const { return nodes_.at(static_cast<std::size_t>(index)); }

    int resolve(const std::string& value) const {
        auto direct = node_index_.find(value);
        if (direct != node_index_.end()) return direct->second;
        const std::string wanted = lower(value);
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            if (lower(nodes_[i].id) == wanted || lower(nodes_[i].label) == wanted) return static_cast<int>(i);
        }
        throw std::runtime_error("Unknown node '" + value + "'. Use an exact node ID or label from the graph.");
    }

    bool edge_allowed(const Edge& edge, bool accessible_mode) const {
        if (!accessible_mode) return true;
        return edge.accessible && edge.kind != "stairs" && edge.kind != "stairs_connector" && edge.kind != "mapped_nonaccessible_walk";
    }

    // Admissible A* heuristic: straight-line distance divided by the fastest
    // speed any edge allows, so it can never overestimate the remaining time.
    // The flat projection differs from the great-circle distance by well under
    // 0.1% across campus; multiplying by 0.999 keeps it a safe lower bound.
    //
    // A building's own node reaches its doors without walking (it sits at the
    // building's centre), so when the current node or the goal is one, the
    // estimate leaves out that building's reach to its farthest door:
    // max(0, distance - reach(current) - reach(goal)) / speed.
    double heuristic(int current, int goal) const {
        if (!nodes_[current].has_coordinates || !nodes_[goal].has_coordinates) return 0.0;
        const double dx = x_[static_cast<std::size_t>(current)] - x_[static_cast<std::size_t>(goal)];
        const double dy = y_[static_cast<std::size_t>(current)] - y_[static_cast<std::size_t>(goal)];
        const double meters = 0.999 * std::sqrt(dx * dx + dy * dy) - reach_radius_[static_cast<std::size_t>(current)]
                            - reach_radius_[static_cast<std::size_t>(goal)];
        return meters > 0.0 ? meters / std::max(1.37, fastest_speed_mps_) : 0.0;
    }

    // Node types that routes may start or end at but never pass through.
    static bool is_terminal_type(const std::string& type) { return type == "building"; }
    bool is_terminal(int node) const { return terminal_[static_cast<std::size_t>(node)] != 0; }

    double fastest_speed_mps() const { return fastest_speed_mps_; }

    Route shortest_path(int start, int goal, bool accessible_mode) const {
        const double infinity = std::numeric_limits<double>::infinity();
        std::vector<double> distance(nodes_.size(), infinity);
        std::vector<int> previous(nodes_.size(), -1);
        using QueueItem = std::tuple<double, double, int>;
        std::priority_queue<QueueItem, std::vector<QueueItem>, std::greater<QueueItem>> queue;
        distance[start] = 0.0;
        queue.emplace(heuristic(start, goal), 0.0, start);
        int settled = 0;
        const auto& arcs = arcs_[accessible_mode ? 1 : 0];
        while (!queue.empty()) {
            auto [priority, current_distance, current] = queue.top();
            queue.pop();
            if (current_distance != distance[current]) continue;  // stale entry (lazy deletion)
            ++settled;
            if (current == goal) break;
            if (current != start && terminal_[static_cast<std::size_t>(current)]) continue;  // no passing through a building's node
            for (const Arc& arc : arcs[static_cast<std::size_t>(current)]) {
                const int neighbor = arc.to;
                const double candidate = current_distance + arc.seconds;
                if (candidate < distance[neighbor]) {
                    distance[neighbor] = candidate;
                    previous[neighbor] = current;
                    queue.emplace(candidate + heuristic(neighbor, goal), candidate, neighbor);
                }
            }
        }
        if (!std::isfinite(distance[goal])) throw std::runtime_error("No route exists from '" + nodes_[start].id + "' to '" + nodes_[goal].id + "'.");
        Route result{start, goal, distance[goal], accessible_mode, {}, settled};
        for (int current = goal; current != -1; current = previous[current]) result.path.push_back(current);
        std::reverse(result.path.begin(), result.path.end());
        return result;
    }

    Route route(const std::string& start_value, const std::string& goal_value, bool accessible_mode) const {
        return shortest_path(resolve(start_value), resolve(goal_value), accessible_mode);
    }

    // Fastest allowed edge between two neighbouring nodes (there can be
    // parallel edges). Only the left node's adjacency list is scanned, so this
    // is O(degree) rather than O(E); the list keeps edges in file order, so
    // ties resolve exactly as a full scan would.
    const Edge* cheapest_edge(int left, int right, bool accessible_mode) const {
        const Edge* best = nullptr;
        if (left < 0 || static_cast<std::size_t>(left) >= adjacency_all_.size()) return nullptr;
        for (int edge_index : adjacency_all_[static_cast<std::size_t>(left)]) {
            const Edge& edge = edges_[static_cast<std::size_t>(edge_index)];
            if (!edge_allowed(edge, accessible_mode)) continue;
            if (!((edge.source == left && edge.target == right) || (edge.source == right && edge.target == left))) continue;
            if (!best || edge.seconds < best->seconds) best = &edge;
        }
        return best;
    }

    int nearest(double lat, double lng, const std::function<bool(const Node&)>& accept) const {
        int best = -1;
        double best_distance = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            if (!nodes_[i].has_coordinates || !accept(nodes_[i])) continue;
            const double distance = meters_between(lat, lng, nodes_[i].lat, nodes_[i].lng);
            if (distance < best_distance) { best_distance = distance; best = static_cast<int>(i); }
        }
        return best;
    }

private:
    Json document_;
    std::string raw_;
    std::vector<Node> nodes_;
    std::vector<Edge> edges_;
    std::unordered_map<std::string, int> node_index_;
    std::vector<std::vector<int>> adjacency_all_;
    struct Arc { int to; double seconds; };
    std::vector<std::vector<Arc>> arcs_[2];   // [0] standard, [1] step-free
    std::vector<double> x_, y_;               // projected node positions (m)
    std::vector<char> terminal_;              // 1 = start/end only (a building's own node)
    std::vector<double> reach_radius_;        // terminal: distance to its farthest door (m)
    double fastest_speed_mps_ = 1.37;
    std::vector<char> main_component_[2];

    // Iterative depth-first search with an explicit stack: label every
    // connected piece of the graph (respecting the step-free edge rule) and
    // return a flag per node that is set for the largest piece.
    std::vector<char> largest_component(bool accessible_mode) const {
        std::vector<int> component(nodes_.size(), -1);
        std::vector<int> sizes;
        std::vector<int> stack;
        for (std::size_t seed = 0; seed < nodes_.size(); ++seed) {
            if (component[seed] != -1 || terminal_[seed]) continue;  // buildings join the piece that reaches them
            const int id = static_cast<int>(sizes.size());
            sizes.push_back(0);
            component[seed] = id;
            stack.push_back(static_cast<int>(seed));
            while (!stack.empty()) {
                const int current = stack.back();
                stack.pop_back();
                ++sizes[static_cast<std::size_t>(id)];
                if (terminal_[static_cast<std::size_t>(current)]) continue;  // reachable, but not a way through
                for (int edge_index : adjacency_all_[static_cast<std::size_t>(current)]) {
                    const Edge& edge = edges_[static_cast<std::size_t>(edge_index)];
                    if (!edge_allowed(edge, accessible_mode)) continue;
                    const int neighbor = edge.source == current ? edge.target : edge.source;
                    if (component[static_cast<std::size_t>(neighbor)] == -1) {
                        component[static_cast<std::size_t>(neighbor)] = id;
                        stack.push_back(neighbor);
                    }
                }
            }
        }
        const int biggest = sizes.empty() ? -1 : static_cast<int>(std::max_element(sizes.begin(), sizes.end()) - sizes.begin());
        std::vector<char> flags(nodes_.size(), 0);
        for (std::size_t i = 0; i < nodes_.size(); ++i) flags[i] = component[i] == biggest;
        return flags;
    }
};

inline Json cli_result(const Graph& graph, const Route& route) {
    Json::array_t path;
    for (int index : route.path) path.emplace_back(graph.node(index).id);
    return Json(Json::object_t{
        {"start", Json(Json::object_t{{"id", graph.node(route.start).id}, {"label", graph.node(route.start).label}})},
        {"goal", Json(Json::object_t{{"id", graph.node(route.goal).id}, {"label", graph.node(route.goal).label}})},
        {"path", Json(std::move(path))},
        {"estimated_seconds", Json(std::round(route.seconds * 10.0) / 10.0)},
        {"weight_unit", graph.document()["weight_unit"].string("seconds")},
        {"accessible_mode", Json(route.accessible_mode)},
    });
}

} // namespace wayfinder
