#include "include/wayfinder_core.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "Ws2_32.lib")
using socket_type = SOCKET;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_type = int;
#endif

namespace {

using wayfinder::Graph;
using wayfinder::Json;
using wayfinder::Node;
using wayfinder::Route;
using wayfinder::ScheduleBinarySearchTree;
using wayfinder::ScheduleItem;

void close_socket(socket_type socket) {
#ifdef _WIN32
    closesocket(socket);
#else
    close(socket);
#endif
}

std::string url_decode(const std::string& value) {
    std::string result;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '+') {
            result.push_back(' ');
        } else if (value[i] == '%' && i + 2 < value.size()) {
            result.push_back(static_cast<char>(std::stoi(value.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        } else {
            result.push_back(value[i]);
        }
    }
    return result;
}

std::map<std::string, std::string> query_params(const std::string& target, std::string& path) {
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

bool truthy(const std::string& value) {
    const std::string lowered = wayfinder::lower(value);
    return lowered == "1" || lowered == "true" || lowered == "yes";
}

bool parse_point(const std::string& value, double& lat, double& lng) {
    static const std::regex pattern(R"(^\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*$)");
    std::smatch match;
    if (!std::regex_match(value, match, pattern)) return false;
    lat = std::stod(match[1].str());
    lng = std::stod(match[2].str());
    return true;
}

Json node_summary(const Node& node) {
    Json::object_t result{
        {"id", node.id}, {"label", node.label}, {"type", node.type}, {"floor", node.floor},
        {"lat", node.lat}, {"lng", node.lng},
    };
    if (!node.parent_building.empty()) result["parent_building"] = node.parent_building;
    return Json(std::move(result));
}

Json places(const Graph& graph) {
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

Json route_details(const Graph& graph, const std::string& start_value, const std::string& goal_value, bool accessible) {
    auto resolve_endpoint = [&](const std::string& value, Json& snap) {
        double lat = 0.0, lng = 0.0;
        if (!parse_point(value, lat, lng)) return graph.resolve(value);
        const int node = graph.nearest(lat, lng, [&](const Node& candidate) {
            return (candidate.type == "outdoor_path" || candidate.type == "entrance" || candidate.type == "entrance_anchor")
                && (!accessible || candidate.accessible);
        });
        if (node < 0) throw std::runtime_error("No walkway found near that point.");
        snap = Json(Json::object_t{
            {"lat", lat}, {"lng", lng}, {"node", graph.nodes()[node].id},
            {"meters", wayfinder::meters_between(lat, lng, graph.nodes()[node].lat, graph.nodes()[node].lng)},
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

Json nearest_place(const Graph& graph, const std::string& start, const std::string& type, bool accessible) {
    std::vector<std::pair<double, int>> candidates;
    double lat = 0.0, lng = 0.0;
    int start_id;
    if (parse_point(start, lat, lng)) {
        start_id = graph.nearest(lat, lng, [&](const Node& node) { return node.type == "outdoor_path" && (!accessible || node.accessible); });
    } else {
        start_id = graph.resolve(start);
        lat = graph.nodes()[start_id].lat;
        lng = graph.nodes()[start_id].lng;
    }
    if (start_id < 0) throw std::runtime_error("No walkway found near that point.");
    for (std::size_t i = 0; i < graph.nodes().size(); ++i) {
        const Node& node = graph.nodes()[i];
        if (node.type == type && node.has_coordinates) candidates.emplace_back(wayfinder::meters_between(lat, lng, node.lat, node.lng), static_cast<int>(i));
    }
    std::sort(candidates.begin(), candidates.end());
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

Json schedule_item_json(const ScheduleItem& item) {
    return Json(Json::object_t{
        {"class", item.class_name}, {"time", item.time}, {"minutes", item.minutes},
    });
}

Json next_schedule_class(const Graph& graph, const std::string& start, const std::string& now, const std::string& schedule_text, bool accessible) {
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

    Json result = route_details(graph, start, next->class_name, accessible);
    result["found"] = true;
    result["current_time"] = now;
    result["next_class"] = schedule_item_json(*next);
    result["schedule"] = Json(std::move(ordered));
    return result;
}

void send_all(socket_type client, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
#ifdef _WIN32
        const int count = ::send(client, data.data() + sent, static_cast<int>(data.size() - sent), 0);
#else
        const int count = static_cast<int>(::send(client, data.data() + sent, data.size() - sent, 0));
#endif
        if (count <= 0) return;
        sent += static_cast<std::size_t>(count);
    }
}

void response(socket_type client, int status, const std::string& content_type, const std::string& body) {
    const std::string reason = status == 200 ? "OK" : status == 404 ? "Not Found" : status == 400 ? "Bad Request" : "Internal Server Error";
    std::ostringstream headers;
    headers << "HTTP/1.1 " << status << " " << reason << "\r\n"
            << "Content-Type: " << content_type << "\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Access-Control-Allow-Origin: *\r\n"
            << "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    send_all(client, headers.str() + body);
}

void handle_client(socket_type client, const std::filesystem::path& frontend, const Graph& graph) {
    char buffer[65536]{};
#ifdef _WIN32
    const int length = recv(client, buffer, sizeof(buffer) - 1, 0);
#else
    const int length = static_cast<int>(recv(client, buffer, sizeof(buffer) - 1, 0));
#endif
    if (length <= 0) { close_socket(client); return; }
    std::stringstream request(std::string(buffer, static_cast<std::size_t>(length)));
    std::string method, target, version;
    request >> method >> target >> version;
    if (method != "GET") { response(client, 405, "application/json", R"({"error":"GET required"})"); close_socket(client); return; }
    try {
        std::string path;
        const auto query = query_params(target, path);
        if (path == "/api/health") {
            response(client, 200, "application/json; charset=utf-8", Json(Json::object_t{{"ok", true}, {"graph", graph.document()["version"]}, {"nodes", graph.nodes().size()}}).dump());
        } else if (path == "/api/places") {
            response(client, 200, "application/json; charset=utf-8", places(graph).dump());
        } else if (path == "/api/graph") {
            response(client, 200, "application/json; charset=utf-8", graph.raw());
        } else if (path == "/api/route") {
            if (query.find("start") == query.end() || query.find("goal") == query.end() || query.at("start").empty() || query.at("goal").empty()) throw std::invalid_argument("Both 'start' and 'goal' are required.");
            response(client, 200, "application/json; charset=utf-8", route_details(graph, query.at("start"), query.at("goal"), truthy(query.count("accessible") ? query.at("accessible") : "")).dump());
        } else if (path == "/api/nearest") {
            if (query.find("start") == query.end() || query.find("type") == query.end()) throw std::invalid_argument("Both 'start' and 'type' are required.");
            response(client, 200, "application/json; charset=utf-8", nearest_place(graph, query.at("start"), query.at("type"), truthy(query.count("accessible") ? query.at("accessible") : "")).dump());
        } else if (path == "/api/schedule/next") {
            if (query.find("start") == query.end() || query.find("now") == query.end() || query.find("schedule") == query.end()) {
                throw std::invalid_argument("'start', 'now', and 'schedule' are required.");
            }
            response(client, 200, "application/json; charset=utf-8", next_schedule_class(
                graph, query.at("start"), query.at("now"), query.at("schedule"),
                truthy(query.count("accessible") ? query.at("accessible") : "")
            ).dump());
        } else {
            std::string relative = path == "/" ? "index.html" : path.substr(1);
            if (relative.find("..") != std::string::npos) throw std::runtime_error("invalid path");
            const auto file = frontend / relative;
            std::ifstream input(file, std::ios::binary);
            if (!input) { response(client, 404, "application/json", R"({"error":"Not found"})"); }
            else {
                const std::string body((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
                const std::string content_type = file.extension() == ".html" ? "text/html; charset=utf-8" : file.extension() == ".js" ? "text/javascript; charset=utf-8" : file.extension() == ".css" ? "text/css; charset=utf-8" : "application/octet-stream";
                response(client, 200, content_type, body);
            }
        }
    } catch (const std::invalid_argument& error) {
        response(client, 400, "application/json; charset=utf-8", Json(Json::object_t{{"error", error.what()}}).dump());
    } catch (const std::exception& error) {
        response(client, 404, "application/json; charset=utf-8", Json(Json::object_t{{"error", error.what()}}).dump());
    }
    close_socket(client);
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 2;
#endif
    try {
        const auto project_root = wayfinder::project_root_from_executable(argv[0]);
        std::string graph_file = (project_root / "backend" / "sdsu_campus_graph.json").string();
        std::string frontend_dir = (project_root / "frontend").string();
        std::string host = "127.0.0.1";
        int port = 8000;
        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            if (argument == "--graph" && i + 1 < argc) graph_file = argv[++i];
            else if (argument == "--frontend" && i + 1 < argc) frontend_dir = argv[++i];
            else if (argument == "--host" && i + 1 < argc) host = argv[++i];
            else if (argument == "--port" && i + 1 < argc) port = std::stoi(argv[++i]);
        }
        Graph graph;
        graph.load(graph_file);
        socket_type server = ::socket(AF_INET, SOCK_STREAM, 0);
#ifdef _WIN32
        if (server == INVALID_SOCKET) throw std::runtime_error("socket() failed");
#else
        if (server < 0) throw std::runtime_error("socket() failed");
#endif
        int reuse = 1;
        setsockopt(server, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(static_cast<unsigned short>(port));
        address.sin_addr.s_addr = host == "0.0.0.0" ? htonl(INADDR_ANY) : inet_addr(host.c_str());
        if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) throw std::runtime_error("bind() failed");
        if (listen(server, 32) < 0) throw std::runtime_error("listen() failed");
        std::cout << "SDSU Wayfinder C++ server on http://" << host << ":" << port << "\n";
        while (true) {
            sockaddr_in client_address{};
#ifdef _WIN32
            int length = sizeof(client_address);
#else
            socklen_t length = sizeof(client_address);
#endif
            socket_type client = accept(server, reinterpret_cast<sockaddr*>(&client_address), &length);
#ifdef _WIN32
            if (client == INVALID_SOCKET) continue;
#else
            if (client < 0) continue;
#endif
            std::thread(handle_client, client, std::filesystem::path(frontend_dir), std::cref(graph)).detach();
        }
    } catch (const std::exception& error) {
        std::cerr << "wayfinder_server: " << error.what() << "\n";
#ifdef _WIN32
        WSACleanup();
#endif
        return 2;
    }
}
