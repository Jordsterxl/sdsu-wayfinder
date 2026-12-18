// Keep assert() active even in Release builds (Release defines NDEBUG,
// which would otherwise turn every check below into a no-op).
#undef NDEBUG
#include "../include/wayfinder_core.hpp"

#include <cassert>
#include <cmath>
#include <iostream>
#include <set>

int main(int argc, char** argv) {
    wayfinder::ScheduleBinarySearchTree schedule;
    schedule.insert({"GMCS601", "09:00", wayfinder::parse_time_of_day("09:00"), 0});
    schedule.insert({"GMCS333", "11:00", wayfinder::parse_time_of_day("11:00"), 0});
    schedule.insert({"GMCS314", "10:00", wayfinder::parse_time_of_day("10:00"), 0});
    assert(schedule.next_at_or_after(9 * 60 + 15)->class_name == "GMCS314");
    assert(schedule.next_at_or_after(11 * 60)->class_name == "GMCS333");
    assert(schedule.next_at_or_after(12 * 60) == nullptr);

    const std::string graph_file = argc > 1 ? argv[1] : (wayfinder::project_root_from_executable(argv[0]) / "backend" / "sdsu_campus_graph.json").string();
    wayfinder::Graph graph;
    graph.load(graph_file);
    assert(graph.nodes().size() > 12000);
    assert(graph.edges().size() > 28000);
    std::set<std::string> types;
    for (const auto& node : graph.nodes()) types.insert(node.type);
    assert(types.find("building") != types.end());
    assert(types.find("room") != types.end());
    assert(types.find("restroom") != types.end());
    const auto normal = graph.route("GMCS601", "GMCS333", false);
    const auto accessible = graph.route("GMCS601", "GMCS333", true);
    assert(normal.path.front() == normal.start && normal.path.back() == normal.goal);
    assert(accessible.path.front() == accessible.start && accessible.path.back() == accessible.goal);
    assert(accessible.seconds >= normal.seconds);
    for (const auto& edge : graph.edges()) {
        assert(std::isfinite(edge.seconds) && edge.seconds > 0.0);
    }
    std::cout << "backend C++ smoke tests passed\n";
}
