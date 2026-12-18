#include "include/wayfinder_core.hpp"

#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <unordered_map>

using wayfinder::Json;

int main(int argc, char** argv) {
    try {
        const auto project_root = wayfinder::project_root_from_executable(argv[0]);
        std::string graph_file = (project_root / "backend" / "sdsu_campus_graph.json").string();
        std::string output_file = (project_root / "frontend" / "js" / "demo-data.js").string();
        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            if (argument == "--graph" && i + 1 < argc) graph_file = argv[++i];
            else if (argument == "--output" && i + 1 < argc) output_file = argv[++i];
        }

        wayfinder::Graph graph;
        graph.load(graph_file);
        const std::string start_id = "building_013_transit_center_entrance_anchor";
        const std::set<std::string> goal_types{"room", "restroom", "building", "building_level"};
        Json::object_t snapshot;
        snapshot["start"] = start_id;
        snapshot["startLabel"] = "the Transit Center";

        Json::array_t place_rows;
        for (const auto& node : graph.document()["nodes"].as_array()) {
            if (goal_types.find(node["type"].string()) != goal_types.end() || node["type"].string() == "entrance") place_rows.push_back(node);
        }
        snapshot["places"] = Json(Json::object_t{
            {"name", graph.document()["name"]}, {"version", graph.document()["version"]},
            {"assumptions", graph.document()["assumptions"]}, {"places", Json(std::move(place_rows))},
        });

        Json::array_t node_rows;
        std::unordered_map<int, int> node_indexes;
        auto snapshot_node = [&](int index) {
            auto found = node_indexes.find(index);
            if (found != node_indexes.end()) return found->second;
            const auto& node = graph.nodes()[index];
            Json::array_t row{node.id, node.label, node.type, node.floor, node.lat, node.lng, node.parent_building};
            node_rows.emplace_back(std::move(row));
            const int result = static_cast<int>(node_rows.size() - 1);
            node_indexes[index] = result;
            return result;
        };
        std::vector<std::string> kinds;
        std::unordered_map<std::string, int> kind_indexes;
        auto kind_index = [&](const std::string& kind) {
            auto found = kind_indexes.find(kind);
            if (found != kind_indexes.end()) return found->second;
            const int result = static_cast<int>(kinds.size());
            kinds.push_back(kind);
            kind_indexes[kind] = result;
            return result;
        };

        Json::object_t routes;
        for (bool accessible : {false, true}) {
            for (std::size_t i = 0; i < graph.nodes().size(); ++i) {
                const auto& goal = graph.nodes()[i];
                if (goal_types.find(goal.type) == goal_types.end() || goal.id == start_id) continue;
                try {
                    const auto route = graph.route(start_id, goal.id, accessible);
                    Json::array_t path;
                    for (int node : route.path) path.emplace_back(snapshot_node(node));
                    Json::array_t hops;
                    for (std::size_t hop_index = 1; hop_index < route.path.size(); ++hop_index) {
                        const auto* edge = graph.cheapest_edge(route.path[hop_index - 1], route.path[hop_index], accessible);
                        if (!edge) continue;
                        Json::array_t row{kind_index(edge->kind), edge->seconds, edge->has_accessible ? Json(edge->accessible) : Json(nullptr)};
                        if (edge->raw.contains("floor_delta")) row.emplace_back(edge->raw["floor_delta"]);
                        hops.emplace_back(std::move(row));
                    }
                    routes[goal.id + "|" + (accessible ? "1" : "0")] = Json(Json::array_t{
                        Json(std::move(path)), Json(std::move(hops)), std::round(route.seconds * 10.0) / 10.0,
                    });
                } catch (const std::exception&) {
                    // Keep the offline snapshot usable if one optional place
                    // is not routable in a particular mode.
                }
            }
        }
        snapshot["nodes"] = Json(std::move(node_rows));
        Json::array_t kind_rows;
        for (const auto& kind : kinds) kind_rows.emplace_back(kind);
        snapshot["kinds"] = Json(std::move(kind_rows));
        snapshot["routes"] = Json(std::move(routes));
        Json::object_t nearest;
        for (bool accessible : {false, true}) {
            double best = std::numeric_limits<double>::infinity();
            std::string best_id;
            for (const auto& node : graph.nodes()) {
                if (node.type != "restroom") continue;
                try {
                    const auto route = graph.route(start_id, node.id, accessible);
                    if (route.seconds < best) { best = route.seconds; best_id = node.id; }
                } catch (const std::exception&) {
                }
            }
            if (!best_id.empty()) nearest[std::string("restroom|") + (accessible ? "1" : "0")] = best_id;
        }
        snapshot["nearest"] = Json(std::move(nearest));

        std::ofstream output(output_file, std::ios::binary);
        if (!output) throw std::runtime_error("cannot write demo data: " + output_file);
        output << "// AUTO-GENERATED by cpp/build_demo_data.cpp. Do not edit by hand.\n"
               << "window.DEMO_DATA = " << Json(std::move(snapshot)).dump() << ";\n";
        std::cout << "Wrote C++ offline demo snapshot to " << output_file << "\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "build_demo_data: " << error.what() << "\n";
        return 2;
    }
}
