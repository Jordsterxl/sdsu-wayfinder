// Representative tests, one group per required data structure.
//
//   LIST        std::vector route path: starts/ends right, every hop is a real
//               edge, and the hop times add up to the route's total.
//   QUEUE       std::priority_queue drives A*: A* must return exactly the same
//               time as an independent Dijkstra (built here on std::set).
//   HASH TABLE  std::unordered_map id -> index: every id resolves to itself,
//               labels resolve case-insensitively, unknown names throw.
//   BST         ScheduleBinarySearchTree: in-order is sorted (ties keep entry
//               order); next_at_or_after() matches a brute-force scan.
//   GRAPH       adjacency lists + step-free rule: every destination reachable,
//               step-free routes use only allowed edges, GPS snapping lands on
//               the main walkway network.
//
// Build with the other targets (CMake), then run from anywhere:
//     cpp/build/test_data_structures            (Linux/macOS)
//     cpp\build\Release\test_data_structures.exe (Windows)
#include "../include/wayfinder_core.hpp"

#include <iostream>
#include <random>
#include <set>

namespace {

int failures = 0;
int checks = 0;
#define CHECK(cond, what)                                                   \
    do {                                                                    \
        ++checks;                                                           \
        if (!(cond)) {                                                      \
            ++failures;                                                     \
            if (failures <= 20) std::cout << "  FAIL: " << what << "\n";    \
        }                                                                   \
    } while (0)

// Independent shortest-time oracle (Dijkstra on a std::set, its own adjacency).
std::vector<double> reference_dijkstra(const wayfinder::Graph& g, int source, bool accessible) {
    const auto& edges = g.edges();
    std::vector<std::vector<std::pair<int, double>>> adj(g.nodes().size());
    for (const auto& e : edges) {
        if (!g.edge_allowed(e, accessible)) continue;
        adj[e.source].push_back({e.target, e.seconds});
        adj[e.target].push_back({e.source, e.seconds});
    }
    std::vector<double> dist(g.nodes().size(), std::numeric_limits<double>::infinity());
    std::set<std::pair<double, int>> frontier;
    dist[source] = 0.0;
    frontier.insert({0.0, source});
    while (!frontier.empty()) {
        auto [d, u] = *frontier.begin();
        frontier.erase(frontier.begin());
        for (auto [v, w] : adj[u]) {
            if (d + w < dist[v]) {
                if (std::isfinite(dist[v])) frontier.erase({dist[v], v});
                dist[v] = d + w;
                frontier.insert({dist[v], v});
            }
        }
    }
    return dist;
}

bool is_destination(const wayfinder::Node& n) {
    return n.type == "room" || n.type == "restroom" || n.type == "building" || n.type == "building_level";
}

void section(const char* name) { std::cout << "\n[" << name << "]\n"; }

}  // namespace

int main(int argc, char** argv) {
    const std::string graph_file = argc > 1 ? argv[1]
        : (wayfinder::project_root_from_executable(argv[0]) / "backend" / "sdsu_campus_graph.json").string();
    wayfinder::Graph graph;
    graph.load(graph_file);
    const auto& nodes = graph.nodes();
    std::cout << "Loaded " << nodes.size() << " nodes, " << graph.edges().size() << " edges\n";

    std::mt19937 rng(2026);
    std::vector<int> destinations, starts;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (is_destination(nodes[i])) destinations.push_back(static_cast<int>(i));
        if (nodes[i].type == "entrance" || nodes[i].type == "room") starts.push_back(static_cast<int>(i));
    }
    std::shuffle(starts.begin(), starts.end(), rng);
    starts.resize(8);

    // ------------------------------------------------------------------ LIST
    section("LIST: std::vector route path");
    int list_routes = 0;
    for (int accessible = 0; accessible < 2; ++accessible) {
        for (int s : starts) {
            for (std::size_t k = 0; k < destinations.size(); k += 31) {
                const int g = destinations[k];
                if (g == s) continue;
                const auto route = graph.shortest_path(s, g, accessible);
                ++list_routes;
                CHECK(route.path.front() == s && route.path.back() == g, "path endpoints " << nodes[s].id << "->" << nodes[g].id);
                double total = 0.0;
                bool joined = true;
                for (std::size_t i = 1; i < route.path.size(); ++i) {
                    const auto* e = graph.cheapest_edge(route.path[i - 1], route.path[i], accessible);
                    if (!e) { joined = false; break; }
                    total += e->seconds;
                }
                CHECK(joined, "every hop is an edge " << nodes[s].id << "->" << nodes[g].id);
                CHECK(std::abs(total - route.seconds) < 1e-6, "hop times add up " << nodes[s].id << "->" << nodes[g].id);
            }
        }
    }
    std::cout << "  " << list_routes << " paths: endpoints, edges and totals checked\n";

    // ------------------------------------------------------------------ QUEUE
    section("QUEUE: std::priority_queue in A*");
    int astar_routes = 0, astar_wrong = 0;
    for (int accessible = 0; accessible < 2; ++accessible) {
        for (int s : starts) {
            const auto best = reference_dijkstra(graph, s, accessible);
            for (std::size_t k = 0; k < destinations.size(); k += 4) {
                const int g = destinations[k];
                if (g == s) continue;
                const auto route = graph.shortest_path(s, g, accessible);
                ++astar_routes;
                if (std::abs(route.seconds - best[g]) > 1e-6) ++astar_wrong;
                CHECK(std::abs(route.seconds - best[g]) < 1e-6,
                      "A* = Dijkstra " << nodes[s].id << "->" << nodes[g].id << " (" << route.seconds << " vs " << best[g] << ")");
            }
        }
    }
    std::cout << "  " << astar_routes << " A* routes compared with Dijkstra, " << astar_wrong << " differ\n";
    // A* is only guaranteed optimal if the heuristic never overestimates.
    int h_checked = 0;
    for (std::size_t k = 0; k < destinations.size(); k += 40) {
        const int g = destinations[k];
        const auto truth = reference_dijkstra(graph, g, false);  // graph is undirected
        for (std::size_t n = 0; n < nodes.size(); ++n) {
            if (!std::isfinite(truth[n])) continue;
            ++h_checked;
            CHECK(graph.heuristic(static_cast<int>(n), g) <= truth[n] + 1e-9, "heuristic admissible h(" << nodes[n].id << "," << nodes[g].id << ")");
        }
    }
    std::cout << "  heuristic never overestimates (" << h_checked << " node/goal pairs)\n";

    // ------------------------------------------------------------------ HASH TABLE
    section("HASH TABLE: std::unordered_map id -> index");
    bool all_ids = true;
    for (std::size_t i = 0; i < nodes.size(); ++i) all_ids = all_ids && graph.resolve(nodes[i].id) == static_cast<int>(i);
    CHECK(all_ids, "every node id resolves to its own index");
    CHECK(graph.node(graph.resolve("gmcs314")).id == "room_gmcs314", "label lookup is case-insensitive");
    bool threw = false;
    try { graph.resolve("GMCS999"); } catch (const std::exception&) { threw = true; }
    CHECK(threw, "unknown name throws");
    std::cout << "  " << nodes.size() << " ids round-trip; label lookup and unknown-name error checked\n";

    // ------------------------------------------------------------------ BST
    section("BST: ScheduleBinarySearchTree");
    using wayfinder::parse_time_of_day;
    CHECK(parse_time_of_day("9:00 AM") == 540 && parse_time_of_day("12:00 PM") == 720
          && parse_time_of_day("12:00 AM") == 0 && parse_time_of_day("23:59") == 1439, "time parsing");
    threw = false;
    try { parse_time_of_day("25:00"); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw, "invalid time rejected");
    {
        wayfinder::ScheduleBinarySearchTree tree;
        tree.insert({"GMCS601", "11:00", 660, 0});
        tree.insert({"GMCS314", "09:00", 540, 0});
        tree.insert({"GMCS333", "10:00", 600, 0});
        tree.insert({"GMCS413", "10:00", 600, 0});  // same time as GMCS333, entered later
        const auto order = tree.in_order();
        CHECK(order.size() == 4 && order[0].class_name == "GMCS314" && order[1].class_name == "GMCS333"
              && order[2].class_name == "GMCS413" && order[3].class_name == "GMCS601", "in-order is by time, ties in entry order");
        CHECK(tree.next_at_or_after(0)->class_name == "GMCS314", "next before first class");
        CHECK(tree.next_at_or_after(600)->class_name == "GMCS333", "next at an exact start time");
        CHECK(tree.next_at_or_after(601)->class_name == "GMCS601", "next between classes");
        CHECK(tree.next_at_or_after(661) == nullptr, "nothing after the last class");
    }
    {
        // Randomized: 500 entries vs a brute-force scan of a plain vector.
        wayfinder::ScheduleBinarySearchTree tree;
        std::vector<int> times;
        std::uniform_int_distribution<int> minute(7 * 60, 22 * 60);
        for (int i = 0; i < 500; ++i) {
            const int t = minute(rng);
            times.push_back(t);
            tree.insert({"C" + std::to_string(i), "", t, 0});
        }
        const auto order = tree.in_order();
        bool sorted = order.size() == times.size();
        for (std::size_t i = 1; i < order.size(); ++i) sorted = sorted && order[i - 1].minutes <= order[i].minutes;
        CHECK(sorted, "in-order traversal is sorted");
        int mismatches = 0;
        for (int q = 0; q < 1000; ++q) {
            const int now = minute(rng);
            int want = std::numeric_limits<int>::max();
            for (int t : times) if (t >= now) want = std::min(want, t);
            const auto* got = tree.next_at_or_after(now);
            if ((got ? got->minutes : std::numeric_limits<int>::max()) != want) ++mismatches;
        }
        CHECK(mismatches == 0, "next_at_or_after matches brute force (" << mismatches << " mismatches)");
        std::cout << "  500 random classes, 1000 queries match a linear scan; ties and edge cases checked\n";
    }

    // ------------------------------------------------------------------ GRAPH
    section("GRAPH: adjacency lists, step-free rule, snapping");
    bool edges_ok = true;
    for (const auto& e : graph.edges()) edges_ok = edges_ok && e.seconds > 0 && e.source >= 0 && e.target >= 0;
    CHECK(edges_ok, "every edge has valid endpoints and positive time");
    const int transit = graph.resolve("building_013_transit_center_entrance_anchor");
    for (int accessible = 0; accessible < 2; ++accessible) {
        const auto reach = reference_dijkstra(graph, transit, accessible);
        int unreachable = 0;
        for (int g : destinations) if (!std::isfinite(reach[g])) ++unreachable;
        CHECK(unreachable == 0, unreachable << " destinations unreachable (accessible=" << accessible << ")");
    }
    std::cout << "  all " << destinations.size() << " destinations reachable in both modes\n";
    int stepfree_hops = 0;
    bool stepfree_ok = true;
    for (std::size_t k = 0; k < destinations.size(); k += 25) {
        const auto r = graph.shortest_path(transit, destinations[k], true);
        for (std::size_t i = 1; i < r.path.size(); ++i, ++stepfree_hops) {
            const auto* e = graph.cheapest_edge(r.path[i - 1], r.path[i], true);
            stepfree_ok = stepfree_ok && e && graph.edge_allowed(*e, true);
        }
    }
    CHECK(stepfree_ok, "step-free routes use only accessible edges");
    std::cout << "  " << stepfree_hops << " step-free hops use no stairs/inaccessible edges\n";
    std::uniform_real_distribution<double> lat(32.770, 32.779), lng(-117.079, -117.066);
    int snapped_routes = 0;
    for (int i = 0; i < 60; ++i) {
        const int accessible = i % 2;
        const int s = graph.snap(lat(rng), lng(rng), accessible);
        bool ok = s >= 0 && graph.in_main_component(s, accessible);
        if (ok) {
            try { graph.shortest_path(s, graph.resolve("room_gmcs314"), accessible); ++snapped_routes; } catch (const std::exception&) { ok = false; }
        }
        CHECK(ok, "random GPS point snaps onto the main network and routes");
    }
    std::cout << "  " << snapped_routes << "/60 random GPS points snap onto the main network and route to GMCS 314\n";

    std::cout << "\n" << (checks - failures) << " of " << checks << " checks passed\n";
    return failures ? 1 : 0;
}
