#pragma once

// HTTP request handling for the Wayfinder server, kept free of socket code so
// the tests can call every endpoint directly (tests/test_server.cpp).
//
//   handle_request(state, raw_http_request) -> HttpResponse
//
// Endpoints (all GET):
//   /api/health          status, route-cache statistics, worker count
//   /api/places          every searchable place (buildings, rooms, ...)
//   /api/graph           the raw campus graph JSON
//   /api/route           A* route; answered from the LRU cache when possible
//   /api/search          ranked place search (binary search + merge sort)
//   /api/nearest         fastest reachable place of a type (e.g. restroom)
//   /api/schedule/next   next class from a schedule (binary search tree)
//   anything else        a static file from frontend/
//
// Errors: bad or missing input -> 400, unknown place / no route / missing
// file -> 404, non-GET -> 405. The body is always {"error": "..."}.

#include "containers.hpp"
#include "place_search.hpp"
#include "wayfinder_core.hpp"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <string>

namespace wayfinder::server {


using wayfinder::Graph;
using wayfinder::Json;
using wayfinder::Node;
using wayfinder::Route;
using wayfinder::ScheduleBinarySearchTree;
using wayfinder::ScheduleItem;

// Everything the request handlers share. The graph and search index are
// read-only after start-up; the route cache is guarded by its own mutex.
// One cached route: the JSON object (for /api/schedule/next, which adds
// fields to it) and the already-serialised body (for /api/route, so a cache
// hit skips both A* and JSON formatting). Shared, immutable, cheap to copy.
struct CachedRoute {
    Json json;
    std::string body;
};

struct ServerState {
    ServerState(const Graph& g, std::filesystem::path frontend_dir, std::size_t worker_count)
        : graph(g), search(g), frontend(std::move(frontend_dir)), workers(worker_count) {}
    const Graph& graph;
    wayfinder::PlaceSearchIndex search;
    std::filesystem::path frontend;
    std::size_t workers;
    wayfinder::LruCache<std::string, std::shared_ptr<const CachedRoute>> route_cache{256};
    std::mutex route_cache_mutex;
    std::function<std::size_t()> queued_connections = [] { return std::size_t{0}; };
};

struct HttpResponse {
    int status = 200;
    std::string content_type = "application/json; charset=utf-8";
    std::string body;
};

inline HttpResponse json_error(int status, const std::string& message) {
    return {status, "application/json; charset=utf-8", Json(Json::object_t{{"error", message}}).dump()};
}

inline std::string url_decode(const std::string& value) {
    std::string result;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '+') {
            result.push_back(' ');
        } else if (value[i] == '%') {
            if (i + 2 >= value.size() || !std::isxdigit(static_cast<unsigned char>(value[i + 1])) || !std::isxdigit(static_cast<unsigned char>(value[i + 2]))) {
                throw std::invalid_argument("Bad percent-encoding in the URL.");
            }
            result.push_back(static_cast<char>(std::stoi(value.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        } else {
            result.push_back(value[i]);
        }
    }
    return result;
}

inline std::map<std::string, std::string> query_params(const std::string& target, std::string& path) {
    const std::size_t question = target.find('?');
    path = question == std::string::npos ? target : target.substr(0, question);
    std::map<std::string, std::string> result;
    if (question == std::string::npos) return result;
    std::stringstream query(target.substr(question + 1));
    std::string part;
    while (std::getline(query, part, '&')) {
        const std::size_t equal = part.find('=');
        const std::string key = url_decode(part.substr(0, equal));
        const std::string value = equal == std::string::npos ? "" : url_decode(part.substr(equal + 1));
        result[key] = value;
    }
    return result;
}

inline bool truthy(const std::string& value) {
    const std::string lowered = wayfinder::lower(value);
    return lowered == "1" || lowered == "true" || lowered == "yes";
}

// A GPS start farther than this from the nearest walkway is not on campus.
constexpr double max_snap_meters = 3000.0;

inline bool parse_point(const std::string& value, double& lat, double& lng) {
    static const std::regex pattern(R"(^\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*$)");
    std::smatch match;
    if (!std::regex_match(value, match, pattern)) return false;
    lat = std::stod(match[1].str());
    lng = std::stod(match[2].str());
    if (lat < -90 || lat > 90 || lng < -180 || lng > 180) throw std::invalid_argument("Latitude/longitude out of range.");
    return true;
}

inline Json node_summary(const Node& node) {
    Json::object_t result{
        {"id", node.id}, {"label", node.label}, {"type", node.type}, {"floor", node.floor},
        {"lat", node.lat}, {"lng", node.lng},
    };
    if (!node.parent_building.empty()) result["parent_building"] = node.parent_building;
    return Json(std::move(result));
}

inline Json places(const Graph& graph) {
    static const std::set<std::string> place_types{
        "building", "room", "restroom", "entrance", "entrance_anchor", "building_level",
    };
    Json::array_t output;
    const auto& raw_nodes = graph.document()["nodes"].as_array();
    for (std::size_t i = 0; i < graph.nodes().size(); ++i) {
        const Node& node = graph.nodes()[i];
        if (place_types.find(node.type) == place_types.end()) continue;
        const Json& raw = raw_nodes[i];
        Json::object_t item{
            {"id", node.id}, {"label", node.label}, {"type", node.type}, {"floor", node.floor},
            {"lat", node.lat}, {"lng", node.lng},
        };
        for (const char* key : {"entry_floor", "parent_building", "capacity", "features", "floor_confidence", "coordinate_confidence", "routable_destination", "room_directory_building"}) {
            if (raw.contains(key)) item[key] = raw[key];
        }
        if (node.type == "building") {
            const std::string label = node.label;
            const std::size_t left = label.rfind('(');
            const std::size_t right = label.rfind(')');
            if (left != std::string::npos && right == label.size() - 1 && left + 1 < right) item["code"] = label.substr(left + 1, right - left - 1);
            if (raw.contains("public_room_count")) item["public_room_count"] = raw["public_room_count"];
        }
        output.emplace_back(std::move(item));
    }
    return Json(Json::object_t{
        {"name", graph.document()["name"]},
        {"version", graph.document()["version"]},
        {"assumptions", graph.document()["assumptions"]},
        {"places", Json(std::move(output))},
    });
}

inline Json route_details(const Graph& graph, const std::string& start_value, const std::string& goal_value, bool accessible) {
    auto resolve_endpoint = [&](const std::string& value, Json& snap) {
        double lat = 0.0, lng = 0.0;
        if (!parse_point(value, lat, lng)) return graph.resolve(value);
        const int node = graph.snap(lat, lng, accessible);
        if (node < 0) throw std::runtime_error("No walkway found near that point.");
        const double meters = wayfinder::meters_between(lat, lng, graph.nodes()[node].lat, graph.nodes()[node].lng);
        if (meters > max_snap_meters) {
            throw std::invalid_argument("That location is " + std::to_string(static_cast<int>(meters / 1000.0 + 0.5)) + " km from campus; pick a start on campus.");
        }
        const double speed = graph.document()["assumptions"]["walking_speed_mps"].number(1.37);
        snap = Json(Json::object_t{
            {"lat", lat}, {"lng", lng}, {"node", graph.nodes()[node].id},
            {"meters", std::round(meters * 10.0) / 10.0},
            {"seconds", std::round(meters / speed * 10.0) / 10.0},  // walk from the GPS point to the path
        });
        return node;
    };

    Json snap;
    const int start = resolve_endpoint(start_value, snap);
    const int goal = resolve_endpoint(goal_value, snap);
    const Route route = graph.shortest_path(start, goal, accessible);
    Json result = wayfinder::cli_result(graph, route);
    Json::array_t node_rows;
    Json::array_t hops;
    for (int index : route.path) node_rows.push_back(node_summary(graph.nodes()[index]));
    for (std::size_t i = 1; i < route.path.size(); ++i) {
        const auto* edge = graph.cheapest_edge(route.path[i - 1], route.path[i], accessible);
        Json::object_t hop;
        if (edge) {
            hop["kind"] = edge->kind;
            hop["seconds"] = edge->seconds;
            hop["accessible"] = edge->has_accessible ? Json(edge->accessible) : Json(nullptr);
            if (edge->raw.contains("floor_delta")) hop["floor_delta"] = edge->raw["floor_delta"];
        }
        hops.emplace_back(std::move(hop));
    }
    result["nodes"] = Json(std::move(node_rows));
    result["hops"] = Json(std::move(hops));
    if (!snap.is_null()) result["snap"] = Json(Json::object_t{{"from", snap}});
    return result;
}

// /api/route goes through a least-recently-used cache. Popular trips
// (the same start, destination and mode) are answered from memory without
// running A* again; the least recently used trip is dropped when full.
// The second value reports whether the answer came from the cache.
inline std::pair<std::shared_ptr<const CachedRoute>, bool> cached_route(ServerState& state, const std::string& start, const std::string& goal, bool accessible) {
    const std::string key = std::string(accessible ? "1" : "0") + "|" + start + "|" + goal;
    std::shared_ptr<const CachedRoute> entry;
    {
        std::lock_guard<std::mutex> lock(state.route_cache_mutex);
        if (state.route_cache.get(key, entry)) return {entry, true};
    }
    Json json = route_details(state.graph, start, goal, accessible);  // A* outside the lock
    std::string body = json.dump();
    entry = std::make_shared<const CachedRoute>(CachedRoute{std::move(json), std::move(body)});
    {
        std::lock_guard<std::mutex> lock(state.route_cache_mutex);
        state.route_cache.put(key, entry);
    }
    return {entry, false};
}

// Body for /api/route: the cached text with "cached": true/false added.
inline std::string route_body(const std::pair<std::shared_ptr<const CachedRoute>, bool>& route) {
    const std::string& body = route.first->body;  // always a JSON object "{...}"
    return "{\"cached\":" + std::string(route.second ? "true" : "false") + (body.size() > 2 ? "," : "") + body.substr(1);
}

// /api/search: ranked place suggestions from the sorted key index.
inline Json search_places(const ServerState& state, const std::string& query, const std::string& limit_text) {
    std::size_t limit = 8;
    if (!limit_text.empty()) {
        int parsed = 0;
        try { parsed = std::stoi(limit_text); } catch (const std::exception&) { parsed = 0; }
        if (parsed < 1 || parsed > 50) throw std::invalid_argument("'limit' must be a whole number from 1 to 50.");
        limit = static_cast<std::size_t>(parsed);
    }
    if (query.size() > 100) throw std::invalid_argument("'q' must be 100 characters or fewer.");
    bool linear = false;
    const auto hits = state.search.search(query, limit, &linear);
    Json::array_t rows;
    for (const auto& hit : hits) {
        const Node& node = state.graph.node(hit.node);
        Json::object_t row{{"id", node.id}, {"label", node.label}, {"type", node.type}, {"score", hit.score}};
        if (!node.parent_building.empty()) row["parent_building"] = node.parent_building;
        rows.emplace_back(std::move(row));
    }
    return Json(Json::object_t{
        {"query", query},
        {"count", rows.size()},
        {"method", linear ? "binary search (prefix) + linear substring scan" : "binary search (prefix)"},
        {"results", Json(std::move(rows))},
    });
}

inline Json nearest_place(const Graph& graph, const std::string& start, const std::string& type, bool accessible) {
    std::vector<std::pair<double, int>> candidates;
    double lat = 0.0, lng = 0.0;
    int start_id;
    if (parse_point(start, lat, lng)) {
        start_id = graph.snap(lat, lng, accessible, /*paths_only=*/true);
    } else {
        start_id = graph.resolve(start);
        lat = graph.nodes()[start_id].lat;
        lng = graph.nodes()[start_id].lng;
    }
    if (start_id < 0) throw std::runtime_error("No walkway found near that point.");
    if (wayfinder::meters_between(lat, lng, graph.nodes()[start_id].lat, graph.nodes()[start_id].lng) > max_snap_meters) {
        throw std::invalid_argument("That location is too far from campus; pick a start on campus.");
    }
    for (std::size_t i = 0; i < graph.nodes().size(); ++i) {
        const Node& node = graph.nodes()[i];
        if (node.type == type && node.has_coordinates) candidates.emplace_back(wayfinder::meters_between(lat, lng, node.lat, node.lng), static_cast<int>(i));
    }
    // Closest first (straight-line distance); merge sort keeps equal distances in graph order.
    wayfinder::algo::merge_sort(candidates, [](const std::pair<double, int>& a, const std::pair<double, int>& b) { return a.first < b.first; });
    Json best;
    double best_seconds = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < std::min<std::size_t>(8, candidates.size()); ++i) {
        try {
            const Route route = graph.shortest_path(start_id, candidates[i].second, accessible);
            if (route.seconds < best_seconds) {
                best_seconds = route.seconds;
                best = route_details(graph, graph.nodes()[start_id].id, graph.nodes()[candidates[i].second].id, accessible);
            }
        } catch (const std::exception&) {
        }
    }
    if (best.is_null()) throw std::runtime_error("No reachable " + type + " found.");
    best["candidates_checked"] = static_cast<int>(std::min<std::size_t>(8, candidates.size()));
    return best;
}

inline Json schedule_item_json(const ScheduleItem& item) {
    return Json(Json::object_t{
        {"class", item.class_name}, {"time", item.time}, {"minutes", item.minutes},
    });
}

inline Json next_schedule_class(ServerState& state, const std::string& start, const std::string& now, const std::string& schedule_text, bool accessible) {
    const Graph& graph = state.graph;
    const int now_minutes = wayfinder::parse_time_of_day(now);
    Json parsed;
    try {
        parsed = Json::parse(schedule_text);
    } catch (const std::exception& error) {
        throw std::invalid_argument(std::string("Invalid schedule JSON: ") + error.what());
    }
    if (!parsed.is_array()) throw std::invalid_argument("Schedule must be a JSON array of {class,time} entries.");

    ScheduleBinarySearchTree schedule;
    for (const auto& raw_item : parsed.as_array()) {
        if (!raw_item.is_object()) throw std::invalid_argument("Each schedule entry must be an object with class and time.");
        const std::string class_name = raw_item["class"].string();
        const std::string time = raw_item["time"].string();
        if (class_name.empty() || time.empty()) throw std::invalid_argument("Each schedule entry needs a non-empty class and time.");
        const int minutes = wayfinder::parse_time_of_day(time);
        graph.resolve(class_name); // Validate every user entry before routing.
        schedule.insert(ScheduleItem{class_name, time, minutes, 0});
    }

    Json::array_t ordered;
    for (const auto& item : schedule.in_order()) ordered.emplace_back(schedule_item_json(item));
    const ScheduleItem* next = schedule.next_at_or_after(now_minutes);
    if (!next) {
        return Json(Json::object_t{
            {"found", false}, {"current_time", now},
            {"message", "There are no remaining classes at or after the current time."},
            {"schedule", Json(std::move(ordered))},
        });
    }

    Json result = cached_route(state, start, next->class_name, accessible).first->json;
    result["found"] = true;
    result["current_time"] = now;
    result["next_class"] = schedule_item_json(*next);
    result["schedule"] = Json(std::move(ordered));
    return result;
}

inline std::string content_type_for(const std::filesystem::path& file) {
    const std::string ext = lower(file.extension().string());
    if (ext == ".html") return "text/html; charset=utf-8";
    if (ext == ".js") return "text/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".png") return "image/png";
    if (ext == ".svg") return "image/svg+xml";
    return "application/octet-stream";
}

// Parse one raw HTTP request and produce the response. Never throws.
inline HttpResponse handle_request(ServerState& state, const std::string& raw_request) {
    const Graph& graph = state.graph;
    std::stringstream request(raw_request);
    std::string method, target, version;
    request >> method >> target >> version;
    if (method.empty() || target.empty()) return json_error(400, "Malformed HTTP request.");
    if (method != "GET") return json_error(405, "GET required");
    const std::string json_type = "application/json; charset=utf-8";
    try {
        std::string path;
        const auto query = query_params(target, path);
        auto flag = [&query](const char* key) { return truthy(query.count(key) ? query.at(key) : ""); };
        if (path == "/api/health") {
            Json::object_t cache;
            {
                std::lock_guard<std::mutex> lock(state.route_cache_mutex);
                cache = Json::object_t{
                    {"size", state.route_cache.size()}, {"capacity", state.route_cache.capacity()},
                    {"hits", state.route_cache.hits()}, {"misses", state.route_cache.misses()},
                    {"evictions", state.route_cache.evictions()},
                };
            }
            return {200, json_type, Json(Json::object_t{
                {"ok", true}, {"graph", graph.document()["version"]}, {"nodes", graph.nodes().size()},
                {"route_cache", Json(std::move(cache))},
                {"workers", state.workers}, {"queued_connections", state.queued_connections()},
                {"search_keys", state.search.keys().size()},
            }).dump()};
        }
        if (path == "/api/places") return {200, json_type, places(graph).dump()};
        if (path == "/api/graph") return {200, json_type, graph.raw()};
        if (path == "/api/route") {
            if (query.find("start") == query.end() || query.find("goal") == query.end() || query.at("start").empty() || query.at("goal").empty()) throw std::invalid_argument("Both 'start' and 'goal' are required.");
            return {200, json_type, route_body(cached_route(state, query.at("start"), query.at("goal"), flag("accessible")))};
        }
        if (path == "/api/search") {
            if (query.find("q") == query.end()) throw std::invalid_argument("'q' is required.");
            return {200, json_type, search_places(state, query.at("q"), query.count("limit") ? query.at("limit") : "").dump()};
        }
        if (path == "/api/nearest") {
            if (query.find("start") == query.end() || query.find("type") == query.end() || query.at("start").empty()) throw std::invalid_argument("Both 'start' and 'type' are required.");
            static const std::set<std::string> nearest_types{"restroom", "room", "building", "entrance"};
            if (nearest_types.find(query.at("type")) == nearest_types.end()) throw std::invalid_argument("'type' must be restroom, room, building or entrance.");
            return {200, json_type, nearest_place(graph, query.at("start"), query.at("type"), flag("accessible")).dump()};
        }
        if (path == "/api/schedule/next") {
            if (query.find("start") == query.end() || query.find("now") == query.end() || query.find("schedule") == query.end()) {
                throw std::invalid_argument("'start', 'now', and 'schedule' are required.");
            }
            return {200, json_type, next_schedule_class(state, query.at("start"), query.at("now"), query.at("schedule"), flag("accessible")).dump()};
        }
        if (path.rfind("/api/", 0) == 0) return json_error(404, "Unknown API endpoint '" + path + "'.");

        const std::string relative = path == "/" ? "index.html" : path.substr(1);
        if (relative.find("..") != std::string::npos) return json_error(400, "Invalid path.");
        const auto file = state.frontend / relative;
        std::ifstream input(file, std::ios::binary);
        if (!input || std::filesystem::is_directory(file)) return json_error(404, "Not found");
        std::string body((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        return {200, content_type_for(file), std::move(body)};
    } catch (const std::invalid_argument& error) {
        return json_error(400, error.what());
    } catch (const std::exception& error) {
        return json_error(404, error.what());
    }
}

}  // namespace wayfinder::server
