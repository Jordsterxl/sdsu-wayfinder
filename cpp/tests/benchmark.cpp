// Timing measurements used in the technical report (not part of ctest).
//   cpp/build/benchmark [graph.json]
#include "../include/server_core.hpp"

#include <chrono>
#include <iomanip>
#include <iostream>
#include <random>

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Dijkstra with the same binary heap and early exit at the goal, but no
// heuristic: shows how much the A* heuristic saves.
std::pair<double, int> dijkstra(const wayfinder::Graph& g, int s, int t) {
    static std::vector<std::vector<std::pair<int, double>>> cached;
    if (cached.empty()) {
        cached.resize(g.nodes().size());
        for (const auto& e : g.edges()) { cached[e.source].push_back({e.target, e.seconds}); cached[e.target].push_back({e.source, e.seconds}); }
    }
    std::vector<double> dist(g.nodes().size(), std::numeric_limits<double>::infinity());
    using Item = std::pair<double, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> pq;
    dist[s] = 0; pq.push({0, s});
    int settled = 0;
    while (!pq.empty()) {
        auto [d, u] = pq.top(); pq.pop();
        if (d != dist[u]) continue;
        ++settled;
        if (u == t) break;
        if (u != s && g.is_terminal(u)) continue;  // same rule as A*: no passing through a building
        for (auto [v, w] : cached[u]) if (d + w < dist[v]) { dist[v] = d + w; pq.push({dist[v], v}); }
    }
    return {dist[t], settled};
}

void row(const std::string& what, double value, const std::string& unit) {
    std::cout << "  " << std::left << std::setw(58) << what << std::right << std::setw(10) << std::fixed << std::setprecision(value < 10 ? 3 : 1) << value << " " << unit << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    const std::string file = argc > 1 ? argv[1] : (wayfinder::project_root_from_executable(argv[0]) / "backend" / "sdsu_campus_graph.json").string();
    std::cout << "SDSU Wayfinder benchmark (" << (sizeof(void*) * 8) << "-bit, optimised build)\n\n";
    auto t0 = Clock::now();
    wayfinder::Graph graph;
    graph.load(file);
    row("load + parse graph JSON, build hash table/adjacency/DFS", ms_since(t0), "ms");
    std::cout << "  (" << graph.nodes().size() << " nodes, " << graph.edges().size() << " edges; A* estimate assumes at most "
              << std::fixed << std::setprecision(2) << graph.fastest_speed_mps() << " m/s)\n\n";

    std::mt19937 rng(7);
    std::vector<int> from, to;
    for (std::size_t i = 0; i < graph.nodes().size(); ++i) {
        const auto& n = graph.nodes()[i];
        if (n.type == "entrance") from.push_back(static_cast<int>(i));
        if (n.type == "room" || n.type == "restroom" || n.type == "building") to.push_back(static_cast<int>(i));
    }
    std::vector<std::pair<int, int>> pairs;
    for (int i = 0; i < 300; ++i) pairs.push_back({from[rng() % from.size()], to[rng() % to.size()]});

    std::cout << "Routing (300 random entrance -> destination trips)\n";
    t0 = Clock::now();
    long astar_settled = 0;
    for (auto [s, g] : pairs) astar_settled += graph.shortest_path(s, g, false).settled;
    row("A* (binary-heap priority queue + straight-line heuristic)", ms_since(t0) / pairs.size(), "ms/route");
    row("  nodes A* settles per route", static_cast<double>(astar_settled) / pairs.size(), "nodes");
    t0 = Clock::now();
    long settled = 0;
    for (auto [s, g] : pairs) settled += dijkstra(graph, s, g).second;
    row("Dijkstra, same heap, no heuristic", ms_since(t0) / pairs.size(), "ms/route");
    row("  nodes Dijkstra settles per route", static_cast<double>(settled) / pairs.size(), "nodes");

    wayfinder::server::ServerState state(graph, "frontend", 1);
    auto request = [&](int s, int g) {
        return wayfinder::server::handle_request(state, "GET /api/route?start=" + graph.nodes()[s].id + "&goal=" + graph.nodes()[g].id + " HTTP/1.1\r\n\r\n");
    };
    // 200 trips fit in the 256-entry cache. (Cycling 300 distinct trips
    // through it would evict every entry before reuse: LRU's worst case.)
    const std::vector<std::pair<int, int>> trips(pairs.begin(), pairs.begin() + 200);
    t0 = Clock::now();
    for (auto [s, g] : trips) request(s, g);
    row("/api/route, first request (A* + JSON, cache miss)", ms_since(t0) / trips.size(), "ms");
    t0 = Clock::now();
    for (auto [s, g] : trips) request(s, g);
    row("/api/route, repeated request (LRU cache hit)", ms_since(t0) / trips.size(), "ms");
    std::cout << "  (cache: " << state.route_cache.hits() << " hits, " << state.route_cache.misses() << " misses)\n";
    std::uniform_real_distribution<double> lat(32.770, 32.779), lng(-117.079, -117.066);
    t0 = Clock::now();
    for (int i = 0; i < 300; ++i) graph.snap(lat(rng), lng(rng), false);
    row("GPS snap (linear scan of walkway nodes)", ms_since(t0) / 300, "ms");

    std::cout << "\nPlace search (" << state.search.keys().size() << " sorted keys)\n";
    std::vector<std::string> queries;
    for (const auto& key : state.search.keys()) for (std::size_t len = 1; len <= key.text.size() && len <= 6; ++len) queries.push_back(key.text.substr(0, len));
    std::cout << "  (" << queries.size() << " prefix queries)\n";
    const int reps = 3;
    t0 = Clock::now();
    for (int r = 0; r < reps; ++r) for (const auto& q : queries) state.search.search(q, 8);
    const double indexed = ms_since(t0) * 1000.0 / (reps * queries.size());
    t0 = Clock::now();
    for (int r = 0; r < reps; ++r) for (const auto& q : queries) state.search.search_linear(q, 8);
    const double linear = ms_since(t0) * 1000.0 / (reps * queries.size());
    row("indexed search (binary search, scan only if needed)", indexed, "us/query");
    row("linear search (score every place)", linear, "us/query");

    std::cout << "\nSchedule BST vs. linear scan (10,000 classes, 100,000 lookups)\n";
    wayfinder::ScheduleBinarySearchTree tree;
    std::vector<int> times;
    std::uniform_int_distribution<int> minute(0, 1439);
    for (int i = 0; i < 10000; ++i) { const int t = minute(rng); times.push_back(t); tree.insert({"C", "", t, 0}); }
    long sink = 0;
    t0 = Clock::now();
    for (int i = 0; i < 100000; ++i) { const auto* n = tree.next_at_or_after(minute(rng)); sink += n ? n->minutes : 0; }
    row("BST next_at_or_after", ms_since(t0) * 1000.0 / 100000, "us/lookup");
    t0 = Clock::now();
    for (int i = 0; i < 100000; ++i) { const int now = minute(rng); int best = 99999; for (int t : times) if (t >= now && t < best) best = t; sink += best; }
    row("linear scan of a vector", ms_since(t0) * 1000.0 / 100000, "us/lookup");

    std::cout << "\nSorting 1,000,000 random ints\n";
    std::vector<int> a(1000000);
    for (auto& v : a) v = static_cast<int>(rng());
    auto b = a;
    t0 = Clock::now();
    wayfinder::algo::merge_sort(a, std::less<int>());
    row("our merge_sort", ms_since(t0), "ms");
    t0 = Clock::now();
    std::stable_sort(b.begin(), b.end());
    row("std::stable_sort (reference)", ms_since(t0), "ms");
    std::cout << (a == b ? "\n(results identical)\n" : "\nMISMATCH\n") << (sink == 42 ? " " : "");
}
