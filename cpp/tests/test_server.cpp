// Keep assert() active even in Release builds (Release defines NDEBUG,
// which would otherwise turn every check below into a no-op).
#undef NDEBUG
#include "../include/wayfinder_core.hpp"

#include <cassert>
#include <iostream>

int main(int argc, char** argv) {
    const std::string graph_file = argc > 1 ? argv[1] : (wayfinder::project_root_from_executable(argv[0]) / "backend" / "sdsu_campus_graph.json").string();
    wayfinder::Graph graph;
    graph.load(graph_file);
    const int snapped = graph.nearest(32.776617, -117.069395, [](const wayfinder::Node& node) {
        return node.type == "outdoor_path" || node.type == "entrance" || node.type == "entrance_anchor";
    });
    assert(snapped >= 0);
    const auto route = graph.route("building_013_transit_center_entrance_anchor", "GMCS314", true);
    assert(!route.path.empty());
    assert(route.accessible_mode);
    std::cout << "server C++ routing/snap smoke tests passed\n";
}
