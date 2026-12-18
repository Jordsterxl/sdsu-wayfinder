// SDSU Wayfinder: one end-to-end run through the whole system.
//
//   main [graph.json] [--now HH:MM]
//
// A student's day is given out of order. The program
//   1. loads the campus graph            (hash table, adjacency lists, DFS stack)
//   2. finds each class room by name      (hash table / linear fallback)
//   3. puts the schedule in a BST         (binary search tree, in-order = sorted day)
//   4. picks the next class after "now"   (BST ceiling search)
//   5. searches for it as a user would    (sorted keys + binary search, merge-sort ranking)
//   6. routes there from the dorm         (A* with a binary-heap priority queue)
//   7. asks again, as a refresh would     (LRU cache = linked list + hash map)
// and prints what each step produced. Exit code 0 means every step worked.
#include "include/containers.hpp"
#include "include/place_search.hpp"
#include "include/wayfinder_core.hpp"

#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

struct ClassEntry {
    std::string room;
    std::string time;
};

void heading(int step, const std::string& text) { std::cout << "\n" << step << ". " << text << "\n"; }

std::string minutes_text(double seconds) {
    const int s = static_cast<int>(seconds + 0.5);
    return std::to_string(s / 60) + " min " + std::to_string(s % 60) + " s";
}

double walked_meters(const wayfinder::Graph& graph, const wayfinder::Route& route) {
    double total = 0.0;
    for (std::size_t i = 1; i < route.path.size(); ++i) {
        const auto& a = graph.node(route.path[i - 1]);
        const auto& b = graph.node(route.path[i]);
        if (a.has_coordinates && b.has_coordinates && a.type != "building" && b.type != "building") {
            total += wayfinder::meters_between(a.lat, a.lng, b.lat, b.lng);
        }
    }
    return total;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        std::string graph_file = (wayfinder::project_root_from_executable(argv[0]) / "backend" / "sdsu_campus_graph.json").string();
        std::string now = "09:30";
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--now" && i + 1 < argc) now = argv[++i];
            else graph_file = arg;
        }

        heading(1, "Load the campus graph");
        wayfinder::Graph graph;
        graph.load(graph_file);
        std::cout << "   " << graph.nodes().size() << " nodes, " << graph.edges().size() << " edges\n";

        heading(2, "Find each class room by name (hash table)");
        const std::vector<ClassEntry> day{{"GMCS 333", "10:00"}, {"AH 2103", "1:00 PM"}, {"GMCS314", "9:00 AM"}, {"LH 245", "11:00"}};
        const wayfinder::PlaceSearchIndex search(graph);
        wayfinder::ScheduleBinarySearchTree schedule;
        int order = 0;
        for (const auto& c : day) {
            // A user types "GMCS 333"; the graph's labels are "GMCS333". Take the best search hit.
            const auto hits = search.search(c.room, 1);
            if (hits.empty()) throw std::runtime_error("No room matches '" + c.room + "'.");
            const auto& room = graph.node(hits[0].node);
            const int index = graph.resolve(room.id);  // hash table: id -> index, O(1)
            std::cout << "   " << std::left << std::setw(9) << c.room << " -> " << room.id << " (node " << index << ")\n";
            schedule.insert({room.id, c.time, wayfinder::parse_time_of_day(c.time), order++});
        }

        heading(3, "Schedule in time order (BST in-order traversal)");
        for (const auto& item : schedule.in_order()) std::cout << "   " << std::setw(8) << item.time << "  " << item.class_name << "\n";

        heading(4, "Next class at or after " + now + " (BST ceiling search)");
        const auto* next = schedule.next_at_or_after(wayfinder::parse_time_of_day(now));
        if (!next) {
            std::cout << "   No more classes today.\n";
            return 0;
        }
        std::cout << "   " << next->class_name << " at " << next->time << "\n";

        heading(5, "Search the way a user would type it: \"gmcs 3\" (binary search + merge sort)");
        for (const auto& hit : search.search("gmcs 3", 4)) std::cout << "   " << std::setw(3) << hit.score << "  " << graph.node(hit.node).label << "\n";

        heading(6, "Route from Maya Hall to the next class (A* + priority queue)");
        const std::string start = "building_002_maya";
        for (bool step_free : {false, true}) {
            const auto route = graph.route(start, next->class_name, step_free);
            std::cout << "   " << (step_free ? "step-free: " : "fastest:   ") << minutes_text(route.seconds) << ", about "
                      << static_cast<int>(walked_meters(graph, route) + 0.5) << " m walked, " << route.path.size() << " points, "
                      << route.settled << " nodes searched\n";
        }

        heading(7, "Ask again, as a page refresh would (LRU cache)");
        wayfinder::LruCache<std::string, std::shared_ptr<const wayfinder::Route>> cache(64);
        const std::string key = "0|" + start + "|" + next->class_name;
        for (int attempt = 1; attempt <= 2; ++attempt) {
            std::shared_ptr<const wayfinder::Route> route;
            const bool hit = cache.get(key, route);
            if (!hit) {
                route = std::make_shared<const wayfinder::Route>(graph.route(start, next->class_name, false));
                cache.put(key, route);
            }
            std::cout << "   request " << attempt << ": " << (hit ? "cache hit  -> " : "cache miss -> ") << minutes_text(route->seconds) << "\n";
        }
        std::cout << "\nAll steps worked.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 2;
    }
}
