// Server tests: every endpoint and every error path, called through the same
// handle_request() the real server uses (no sockets needed).
//
//   cpp/build/test_server            (Linux/macOS)
//   cpp\build\Release\test_server.exe (Windows)
#undef NDEBUG
#include "../include/server_core.hpp"

#include <atomic>
#include <iostream>
#include <thread>
#include <vector>

namespace {

int failures = 0;
int checks = 0;
#define CHECK(cond, what)                                                \
    do {                                                                 \
        ++checks;                                                        \
        if (!(cond)) {                                                   \
            ++failures;                                                  \
            std::cout << "  FAIL: " << what << "\n";                     \
        }                                                                \
    } while (0)

using wayfinder::Json;
using wayfinder::server::HttpResponse;
using wayfinder::server::ServerState;

HttpResponse get(ServerState& state, const std::string& target, const std::string& method = "GET") {
    return wayfinder::server::handle_request(state, method + " " + target + " HTTP/1.1\r\nHost: localhost\r\n\r\n");
}

Json body(const HttpResponse& response) { return Json::parse(response.body); }

// Status code plus a short note, one line per request.
void expect(ServerState& state, const std::string& target, int status, const std::string& note, const std::string& method = "GET") {
    const auto response = get(state, target, method);
    std::string detail;
    if (status != 200) detail = body(response)["error"].string();
    CHECK(response.status == status, method << " " << target << " -> " << response.status << " (expected " << status << ") " << detail);
    std::cout << "  " << response.status << "  " << method << " " << target.substr(0, 70) << (detail.empty() ? "" : "  -> " + detail.substr(0, 70)) << "   [" << note << "]\n";
}

}  // namespace

int main(int argc, char** argv) {
    const auto root = wayfinder::project_root_from_executable(argv[0]);
    const std::string graph_file = argc > 1 ? argv[1] : (root / "backend" / "sdsu_campus_graph.json").string();
    const std::filesystem::path frontend = std::filesystem::path(graph_file).parent_path().parent_path() / "frontend";
    wayfinder::Graph graph;
    graph.load(graph_file);
    ServerState state(graph, frontend, 4);

    std::cout << "[successful requests]\n";
    {
        const auto health = body(get(state, "/api/health"));
        CHECK(health["ok"].boolean() && health["nodes"].number() == graph.nodes().size(), "health reports the graph");
        const auto places = body(get(state, "/api/places"));
        CHECK(places["places"].is_array() && places["places"].as_array().size() > 500, "places list");

        const std::string route_url = "/api/route?start=building_013_transit_center_entrance_anchor&goal=GMCS314";
        const auto first = body(get(state, route_url));
        const auto second = body(get(state, route_url));
        CHECK(!first["cached"].boolean() && second["cached"].boolean(), "second identical route comes from the LRU cache");
        CHECK(first["estimated_seconds"].number() == second["estimated_seconds"].number()
              && first["path"].as_array().size() == second["path"].as_array().size(), "cached route equals computed route");
        CHECK(first["nodes"].as_array().size() == first["path"].as_array().size()
              && first["hops"].as_array().size() + 1 == first["path"].as_array().size(), "route has one node row per path node, one hop per step");
        const auto stepfree = body(get(state, route_url + "&accessible=1"));
        CHECK(!stepfree["cached"].boolean() && stepfree["accessible_mode"].boolean(), "step-free mode is a separate cache entry");
        CHECK(stepfree["estimated_seconds"].number() >= first["estimated_seconds"].number(), "step-free is never faster");
        const auto cache = body(get(state, "/api/health"))["route_cache"];
        CHECK(cache["hits"].number() == 1 && cache["misses"].number() == 2 && cache["size"].number() == 2, "cache statistics in /api/health");

        const auto gps = body(get(state, "/api/route?start=32.77405,-117.0697&goal=GMCS314"));
        CHECK(gps["snap"]["from"]["seconds"].number() >= 0 && !gps["path"].as_array().empty(), "GPS start snaps onto a walkway");

        const auto search = body(get(state, "/api/search?q=GMCS%20314"));
        CHECK(search["count"].number() >= 1 && search["results"].as_array()[0]["id"].string() == "room_gmcs314", "search finds GMCS 314 first");
        const auto limited = body(get(state, "/api/search?q=gmcs&limit=3"));
        CHECK(limited["count"].number() == 3, "search limit respected");
        const auto none = body(get(state, "/api/search?q=qqqq"));
        CHECK(none["count"].number() == 0, "no match is an empty list, not an error");

        const auto nearest = body(get(state, "/api/nearest?start=GMCS314&type=restroom"));
        CHECK(nearest["goal"]["id"].string().rfind("restroom", 0) == 0 && nearest["candidates_checked"].number() > 0, "nearest restroom");

        const auto next = body(get(state, "/api/schedule/next?start=GMCS601&now=09:30&schedule=" +
            std::string("%5B%7B%22class%22%3A%22GMCS333%22%2C%22time%22%3A%2210%3A00%22%7D%2C%7B%22class%22%3A%22GMCS314%22%2C%22time%22%3A%229%3A00%20AM%22%7D%5D")));
        CHECK(next["found"].boolean() && next["next_class"]["class"].string() == "GMCS333", "schedule picks the next class after 9:30");
        CHECK(next["schedule"].as_array().size() == 2 && next["schedule"].as_array()[0]["class"].string() == "GMCS314", "schedule returned in time order");
        const auto late = body(get(state, "/api/schedule/next?start=GMCS601&now=23:00&schedule=%5B%7B%22class%22%3A%22GMCS333%22%2C%22time%22%3A%2210%3A00%22%7D%5D"));
        CHECK(!late["found"].boolean(), "no class left today is reported, not an error");

        const auto index = get(state, "/");
        CHECK(index.status == 200 && index.content_type.find("text/html") == 0, "serves the frontend");
        std::cout << "  health, places, route (+cache), GPS route, search, nearest, schedule, static files: OK\n";
    }

    std::cout << "\n[error handling: every bad request gets a status code and a message]\n";
    expect(state, "/api/route?start=GMCS314", 400, "missing goal");
    expect(state, "/api/route?start=&goal=GMCS314", 400, "empty start");
    expect(state, "/api/route?start=GMCS314&goal=GMCS999", 404, "unknown room");
    expect(state, "/api/route?start=40.0,-100.0&goal=GMCS314", 400, "GPS point far from campus");
    expect(state, "/api/route?start=95.0,-117.0&goal=GMCS314", 400, "latitude out of range");
    expect(state, "/api/nearest?start=40.0,-100.0&type=restroom", 400, "nearest from far away");
    expect(state, "/api/search", 400, "missing q");
    expect(state, "/api/search?q=lib&limit=0", 400, "limit too small");
    expect(state, "/api/search?q=lib&limit=abc", 400, "limit not a number");
    expect(state, "/api/search?q=" + std::string(150, 'a'), 400, "query too long");
    expect(state, "/api/nearest?start=GMCS314&type=pizza", 400, "unsupported type");
    expect(state, "/api/nearest?start=Nowhere&type=restroom", 404, "unknown start");
    expect(state, "/api/schedule/next?start=GMCS601&now=09:30", 400, "missing schedule");
    expect(state, "/api/schedule/next?start=GMCS601&now=25:00&schedule=%5B%5D", 400, "invalid time");
    expect(state, "/api/schedule/next?start=GMCS601&now=09:30&schedule=%5Bnot-json", 400, "malformed JSON");
    expect(state, "/api/schedule/next?start=GMCS601&now=09:30&schedule=%7B%7D", 400, "schedule not an array");
    expect(state, "/api/schedule/next?start=GMCS601&now=09:30&schedule=%5B%7B%22class%22%3A%22%22%2C%22time%22%3A%2210%3A00%22%7D%5D", 400, "empty class name");
    expect(state, "/api/schedule/next?start=GMCS601&now=09:30&schedule=%5B%7B%22class%22%3A%22GMCS999%22%2C%22time%22%3A%2210%3A00%22%7D%5D", 404, "class room does not exist");
    expect(state, "/api/schedule/next?start=GMCS601&now=09:30&schedule=%5B%7B%22class%22%3A%22GMCS333%22%2C%22time%22%3A%2213%3A00%20PM%22%7D%5D", 400, "13 PM is not a time");
    expect(state, "/api/route?start=%ZZ&goal=GMCS314", 400, "bad percent-encoding");
    expect(state, "/api/unknown", 404, "unknown endpoint");
    expect(state, "/../backend/sdsu_campus_graph.json", 400, "path traversal blocked");
    expect(state, "/missing.html", 404, "missing file");
    expect(state, "/api/health", 405, "POST not allowed", "POST");
    {
        const auto garbage = wayfinder::server::handle_request(state, "");
        CHECK(garbage.status == 400, "empty request -> 400");
        std::cout << "  " << garbage.status << "  (empty request)   [malformed HTTP]\n";
    }

    std::cout << "\n[concurrency: 8 threads share the route cache]\n";
    {
        const std::vector<std::string> goals{"GMCS314", "GMCS333", "GMCS601", "LH245", "AH2103"};
        std::vector<std::thread> threads;
        std::atomic<int> bad{0};
        for (int t = 0; t < 8; ++t) {
            threads.emplace_back([&, t] {
                for (int i = 0; i < 25; ++i) {
                    const auto r = get(state, "/api/route?start=GMCS601&goal=" + goals[static_cast<std::size_t>((t + i) % 5)]);
                    if (r.status != 200 || body(r)["path"].as_array().empty()) ++bad;
                }
            });
        }
        for (auto& thread : threads) thread.join();
        const auto cache = body(get(state, "/api/health"))["route_cache"];
        CHECK(bad.load() == 0, "all 200 concurrent requests succeed");
        CHECK(cache["size"].number() <= cache["capacity"].number(), "cache stays within capacity");
        std::cout << "  200 concurrent route requests OK; cache " << cache["hits"].number() << " hits / "
                  << cache["misses"].number() << " misses so far\n";
    }

    std::cout << "\n" << (checks - failures) << " of " << checks << " server checks passed\n";
    return failures ? 1 : 0;
}
