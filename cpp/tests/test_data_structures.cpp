// Representative tests, one group per data structure and algorithm.
//
//   ARRAY        std::vector route path: starts/ends right, every hop is a
//                real edge, and the hop times add up to the route's total.
//   PRIORITY Q   std::priority_queue drives A*: A* must return exactly the
//                same time as an independent Dijkstra (built on std::set).
//   HASH TABLE   std::unordered_map id -> index: every id resolves to itself,
//                labels resolve case-insensitively, unknown names throw.
//   BST          ScheduleBinarySearchTree: in-order is sorted (ties keep
//                entry order); next_at_or_after() matches a brute-force scan.
//   GRAPH        adjacency lists + step-free rule: every destination
//                reachable, step-free routes use only allowed edges, GPS
//                snapping lands on the main walkway network.
//   STACK        iterative DFS (largest connected piece) agrees with a
//                separate search from the Transit Center.
//   LINKED LIST  LruCache (doubly linked list + hash map) behaves exactly like
//                a simple reference model over 20,000 random operations.
//   FIFO QUEUE   WorkQueue keeps arrival order, rejects work when full, and
//                hands every item to exactly one of several worker threads.
//   SORTING      merge_sort = std::stable_sort on random data (incl. ties).
//   SEARCHING    lower_bound_index = std::lower_bound; the place-search index
//                (binary search) returns exactly what a linear scan returns.
//
// Every failure is printed and makes the program exit with code 1.
//     cpp/build/test_data_structures            (Linux/macOS)
//     cpp\build\Release\test_data_structures.exe (Windows)
#undef NDEBUG
#include "../include/algorithms.hpp"
#include "../include/containers.hpp"
#include "../include/place_search.hpp"
#include "../include/wayfinder_core.hpp"

#include <atomic>
#include <list>
#include <thread>
#include <unordered_map>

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
        // Same rule as the router: a building's own node is a start or an
        // end, never a way through (written independently of Graph's flag).
        if (u != source && g.node(u).type == "building") continue;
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
    section("ARRAY: std::vector route path");
    int list_routes = 0;
    for (int accessible = 0; accessible < 2; ++accessible) {
        for (int s : starts) {
            if (!graph.in_main_component(s, accessible)) continue;  // e.g. a door not confirmed step-free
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
    section("PRIORITY QUEUE: std::priority_queue (min-heap) in A*");
    int astar_routes = 0, astar_wrong = 0;
    for (int accessible = 0; accessible < 2; ++accessible) {
        for (int s : starts) {
            if (!graph.in_main_component(s, accessible)) continue;  // e.g. a door not confirmed step-free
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

    // ------------------------------------------------------------------ STACK
    section("STACK: iterative depth-first search for the main network");
    for (int accessible = 0; accessible < 2; ++accessible) {
        const auto reach = reference_dijkstra(graph, transit, accessible);
        int flagged = 0, mismatched = 0;
        for (std::size_t n = 0; n < nodes.size(); ++n) {
            const bool in_main = graph.in_main_component(static_cast<int>(n), accessible);
            flagged += in_main;
            if (in_main != std::isfinite(reach[n])) ++mismatched;
        }
        CHECK(mismatched == 0, "DFS main component = nodes reachable from the Transit Center (accessible=" << accessible << ", " << mismatched << " differ)");
        std::cout << "  " << (accessible ? "step-free: " : "standard:  ") << flagged << " of " << nodes.size()
                  << " nodes on the main network, matches a separate search\n";
    }

    // ------------------------------------------------------------------ LINKED LIST
    section("LINKED LIST: LruCache (doubly linked list + hash map)");
    {
        wayfinder::LruCache<std::string, int> cache(3);
        int value = 0;
        cache.put("a", 1); cache.put("b", 2); cache.put("c", 3);
        CHECK(cache.get("a", value) && value == 1, "hit returns the stored value");
        cache.put("d", 4);  // evicts b (least recently used), not a
        CHECK(!cache.contains("b") && cache.contains("a") && cache.contains("c") && cache.contains("d"), "evicts the least recently used entry");
        CHECK((cache.keys_by_recency() == std::vector<std::string>{"d", "a", "c"}), "list order is most -> least recent");
        cache.put("c", 30);  // update moves c to the front without growing
        CHECK(cache.size() == 3 && cache.get("c", value) && value == 30, "update replaces the value in place");
        CHECK(cache.hits() == 2 && cache.misses() == 0 && cache.evictions() == 1, "hit/miss/eviction counters");
        CHECK(!cache.get("zzz", value) && cache.misses() == 1, "miss is counted");
        bool threw_cap = false;
        try { wayfinder::LruCache<int, int> bad(0); } catch (const std::invalid_argument&) { threw_cap = true; }
        CHECK(threw_cap, "capacity 0 is rejected");
    }
    {
        // 20,000 random get/put operations against a slow but obvious model:
        // a std::list in recency order, searched linearly.
        wayfinder::LruCache<int, int> cache(16);
        std::list<std::pair<int, int>> model;
        std::uniform_int_distribution<int> key(0, 40), op(0, 2);
        int differences = 0;
        for (int i = 0; i < 20000; ++i) {
            const int k = key(rng);
            auto it = std::find_if(model.begin(), model.end(), [k](const auto& kv) { return kv.first == k; });
            if (op(rng) == 0) {
                if (it != model.end()) model.erase(it);
                else if (model.size() == 16) model.pop_back();
                model.emplace_front(k, i);
                cache.put(k, i);
            } else {
                int got = -1;
                const bool hit = cache.get(k, got);
                const bool want_hit = it != model.end();
                if (want_hit) { const int v = it->second; model.erase(it); model.emplace_front(k, v); if (got != v) ++differences; }
                if (hit != want_hit) ++differences;
            }
        }
        std::vector<int> model_keys;
        for (const auto& kv : model) model_keys.push_back(kv.first);
        CHECK(differences == 0 && cache.keys_by_recency() == model_keys, "LRU matches the reference model (" << differences << " differences)");
        std::cout << "  scripted cases + 20000 random operations match a reference list ("
                  << cache.hits() << " hits, " << cache.misses() << " misses, " << cache.evictions() << " evictions)\n";
    }

    // ------------------------------------------------------------------ FIFO QUEUE
    section("FIFO QUEUE: WorkQueue (std::queue + mutex + condition variable)");
    {
        wayfinder::WorkQueue<int> queue(3);
        CHECK(queue.try_push(1) && queue.try_push(2) && queue.try_push(3), "accepts up to capacity");
        CHECK(!queue.try_push(4), "rejects work when full (server answers 503)");
        int a = 0, b = 0, c = 0;
        CHECK(queue.pop(a) && queue.pop(b) && queue.pop(c) && a == 1 && b == 2 && c == 3, "first in, first out");
        queue.close();
        int unused = 0;
        CHECK(!queue.pop(unused) && !queue.try_push(5), "closed queue stops workers and refuses work");
    }
    {
        // 4 producer threads x 2,500 items, 3 consumer threads.
        wayfinder::WorkQueue<int> queue(64);
        std::vector<std::atomic<int>> seen(10000);
        std::vector<std::thread> consumers;
        std::atomic<int> consumed{0};
        std::vector<std::vector<int>> order(3);
        for (int w = 0; w < 3; ++w) {
            consumers.emplace_back([&, w] {
                int item = 0;
                while (queue.pop(item)) { ++seen[static_cast<std::size_t>(item)]; ++consumed; order[static_cast<std::size_t>(w)].push_back(item); }
            });
        }
        std::vector<std::thread> producers;
        for (int pr = 0; pr < 4; ++pr) {
            producers.emplace_back([&, pr] {
                for (int i = 0; i < 2500; ++i) {
                    const int item = pr * 2500 + i;
                    while (!queue.try_push(item)) std::this_thread::yield();  // full: retry
                }
            });
        }
        for (auto& t : producers) t.join();
        while (queue.size() > 0) std::this_thread::yield();
        queue.close();
        for (auto& t : consumers) t.join();
        bool exactly_once = true;
        for (auto& count : seen) exactly_once = exactly_once && count.load() == 1;
        // Items from one producer must come out in the order it pushed them.
        bool per_producer_fifo = true;
        for (const auto& got : order) {
            std::vector<int> last(4, -1);
            for (int item : got) { per_producer_fifo = per_producer_fifo && item > last[static_cast<std::size_t>(item / 2500)]; last[static_cast<std::size_t>(item / 2500)] = item; }
        }
        CHECK(consumed.load() == 10000 && exactly_once, "every item handled exactly once by 3 workers");
        CHECK(per_producer_fifo, "each producer's items leave in the order they arrived");
        std::cout << "  10000 items from 4 threads -> 3 workers: each handled once, arrival order kept\n";
    }

    // ------------------------------------------------------------------ SORTING
    section("SORTING: merge_sort (stable, O(n log n))");
    {
        int sort_cases = 0;
        bool sorted_ok = true;
        std::uniform_int_distribution<int> small(0, 20);
        for (int n : {0, 1, 2, 3, 7, 64, 1000, 25000}) {
            std::vector<std::pair<int, int>> items;
            for (int i = 0; i < n; ++i) items.emplace_back(small(rng), i);  // many ties; .second = original position
            auto expected = items;
            std::stable_sort(expected.begin(), expected.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
            wayfinder::algo::merge_sort(items, [](const auto& x, const auto& y) { return x.first < y.first; });
            sorted_ok = sorted_ok && items == expected;
            ++sort_cases;
        }
        CHECK(sorted_ok, "merge_sort equals std::stable_sort, ties keep input order");
        std::vector<int> already{1, 2, 3, 4, 5}, reversed{5, 4, 3, 2, 1};
        wayfinder::algo::merge_sort(already, std::less<int>());
        wayfinder::algo::merge_sort(reversed, std::less<int>());
        CHECK(already == reversed && already == (std::vector<int>{1, 2, 3, 4, 5}), "sorted and reversed input");
        std::cout << "  " << sort_cases << " random arrays (0..25000 items, heavy ties) match std::stable_sort\n";
    }

    // ------------------------------------------------------------------ SEARCHING
    section("SEARCHING: binary search + place-search index");
    {
        std::vector<int> sorted_values;
        std::uniform_int_distribution<int> value(0, 5000);
        for (int i = 0; i < 3000; ++i) sorted_values.push_back(value(rng));
        std::sort(sorted_values.begin(), sorted_values.end());
        int wrong = 0;
        for (int key = -5; key <= 5005; ++key) {
            const std::size_t got = wayfinder::algo::lower_bound_index(sorted_values, key, std::less<int>());
            const std::size_t want = static_cast<std::size_t>(std::lower_bound(sorted_values.begin(), sorted_values.end(), key) - sorted_values.begin());
            if (got != want) ++wrong;
        }
        const std::vector<int> empty;
        CHECK(wrong == 0 && wayfinder::algo::lower_bound_index(empty, 3, std::less<int>()) == 0, "lower_bound_index = std::lower_bound (" << wrong << " wrong)");
        std::cout << "  5011 keys over 3000 sorted values agree with std::lower_bound\n";

        wayfinder::PlaceSearchIndex index(graph);
        const auto& keys = index.keys();
        bool keys_sorted = true;
        for (std::size_t i = 1; i < keys.size(); ++i) keys_sorted = keys_sorted && keys[i - 1].text <= keys[i].text;
        CHECK(keys_sorted, "search keys are sorted");
        // Every prefix of every key, plus mixed-case/spaced variants and random strings.
        std::vector<std::string> queries;
        for (const auto& key : keys) {
            for (std::size_t len = 1; len <= key.text.size() && len <= 8; ++len) queries.push_back(key.text.substr(0, len));
        }
        for (const char* q : {"gmcs 314", "GMCS-3", " lh ", "Love Lib", "restroom", "rest storm", "bath library", "women hepner",
                              "basement", "lib", "hall", "314", "2", "zz", "(", "a", "Storm Hall (SH)", "men", "lava"}) queries.emplace_back(q);
        std::uniform_int_distribution<int> letter(0, 35), length(1, 4);
        for (int i = 0; i < 2000; ++i) {
            std::string q;
            for (int j = length(rng); j > 0; --j) { const int c = letter(rng); q.push_back(static_cast<char>(c < 26 ? 'a' + c : '0' + (c - 26))); }
            queries.push_back(q);
        }
        int search_wrong = 0, used_index_only = 0;
        for (const auto& q : queries) {
            for (std::size_t limit : {std::size_t{1}, std::size_t{8}, std::size_t{25}}) {
                bool linear = false;
                const auto fast = index.search(q, limit, &linear);
                const auto slow = index.search_linear(q, limit);
                bool same = fast.size() == slow.size();
                for (std::size_t i = 0; same && i < fast.size(); ++i) same = fast[i].node == slow[i].node && fast[i].score == slow[i].score;
                if (!same) { ++search_wrong; if (search_wrong <= 5) std::cout << "  differs for '" << q << "' limit " << limit << "\n"; }
                if (!linear) ++used_index_only;
            }
        }
        CHECK(search_wrong == 0, "indexed search = linear search (" << search_wrong << " differ)");
        const auto top = index.search("GMCS314", 3);
        CHECK(!top.empty() && graph.node(top[0].node).id == "room_gmcs314" && top[0].score == 100, "exact room number ranks first");
        const auto code = index.search("lh", 3);
        CHECK(!code.empty() && graph.node(code[0].node).type == "building" && code[0].score >= 98, "building code ranks its building first");
        CHECK(index.search("   ", 8).empty() && index.search("!!", 8).empty(), "blank or symbol-only queries return nothing");
        std::cout << "  " << keys.size() << " sorted keys; " << queries.size() * 3 << " queries match a linear scan exactly ("
                  << used_index_only << " answered by binary search alone)\n";
    }

    std::cout << "\n" << (checks - failures) << " of " << checks << " checks passed\n";
    return failures ? 1 : 0;
}
