# SDSU Wayfinder

SDSU Wayfinder is a C++17 campus routing application. It serves the frontend,
loads the SDSU map-backed weighted graph, snaps GPS starts to mapped walkways,
and computes accessible or stair-using A* routes to buildings, rooms, and
restrooms.

## Build and run

Requirements: Visual Studio Build Tools with the C++ workload, CMake, and
Node.js 18+ for the frontend regression test.

```powershell
cmake -S cpp -B cpp/build
cmake --build cpp/build --config Release

cpp\build\Release\wayfinder_server.exe --port 8000
```

Open `http://localhost:8000` after starting the server.

Prebuilt C++ executables are also included in `cpp\bin`. **After changing any
C++ file, rebuild** (the two `cmake` commands above) and copy the new `.exe`
files from `cpp\build\Release` into `cpp\bin`, so the prebuilt copies match the
source.

The command-line A* router is also available:

```powershell
cpp\bin\gmcs_route.exe GMCS601 GMCS333
cpp\bin\gmcs_route.exe --accessible GMCS601 GMCS333
```

The web UI includes **Plan from my schedule**. Add entries such as
`{class: GMCS601, time: 09:00}`, choose the current time and starting point,
and it calls `/api/schedule/next`. The C++ server inserts the entries into a
binary search tree ordered by start time, selects the next class at or after
the current time, and uses A* to route there. The endpoint also accepts
12-hour times such as `9:00 AM`.

Regenerate the offline frontend snapshot with:

```powershell
cpp\bin\build_demo_data.exe
```

Run the C++ and frontend tests (see **Representative tests and sample runs**):

```powershell
cpp\build\Release\test_data_structures.exe
cpp\build\Release\test_backend.exe
cpp\build\Release\test_server.exe
node tests\test_frontend.js
```

## Graph

`backend/sdsu_campus_graph.json` contains 12,818 nodes and 28,931 weighted
edges:

- 76 buildings/destinations
- 199 rooms
- 111 restrooms
- 11,979 outdoor path nodes spaced at approximately 1.5 meters
- 311 mapped stair/step nodes

Outdoor paths use SDSU Concept3D accessible-route geometry. Outdoor path nodes
and path-to-path edges are rejected inside or across mapped building
footprints. A route stays outdoors until it reaches an entrance, then uses
indoor building, stair, elevator, room, or restroom edges.

GMCS's split-level entrance is represented at floor 2.5. Library Dome,
tunnel, Student Computing Hub, and basement connections are represented with
their documented entry levels and elevator alternatives.

The graph is checked against SDSU's current public room directory and map
records. Room door coordinates remain inferred where SDSU does not publish
floor plans or door geometry.

## Project layout

```text
sdsu-wayfinder/
├── backend/
│   └── sdsu_campus_graph.json
├── cpp/
│   ├── include/wayfinder_core.hpp
│   ├── gmcs_route.cpp
│   ├── server.cpp
│   ├── build_demo_data.cpp
│   ├── bin/                 # prebuilt C++ executables
│   ├── set_machine_env.ps1
│   └── tests/               # test_data_structures, test_backend, test_server
├── frontend/
├── samples/                 # sample runs, test output, screenshots
└── tests/test_frontend.js
```

To configure compiler variables for every Windows user, run
`cpp\set_machine_env.ps1` from an Administrator PowerShell. A non-admin
account can use the compiler through the Visual Studio Developer Command
Prompt, but cannot edit machine-wide environment variables.

## Required data structures

All five live in `cpp/include/wayfinder_core.hpp` unless noted. The server
(`cpp/server.cpp`) and the command-line router (`cpp/gmcs_route.cpp`) both use
this header.

| Structure | Where | Why it's used there |
|---|---|---|
| **List** (`std::vector`) | `Graph::nodes_`, `Graph::edges_`, `Route::path`; the `distance` and `previous` arrays in `Graph::shortest_path()`; `ScheduleBinarySearchTree::in_order()` | Every node gets an integer index, so A* can keep its working data in plain arrays with O(1) access. The finished route is a list of node indexes, built by following `previous[]` back from the goal and then reversing it. |
| **Queue** (priority queue, `std::priority_queue` with `std::greater` = min-heap) | `Graph::shortest_path()`: the A* "open set" | A* must always expand the node with the lowest *time so far + estimated time left*. The heap does that in O(log n) per push or pop. Outdated entries are skipped when popped, instead of being deleted. The estimate (`Graph::heuristic()`) is straight-line distance ÷ the fastest speed any edge allows, so it never overestimates and A* returns the truly fastest route. |
| **Hash table** (`std::unordered_map<std::string,int>`) | `Graph::node_index_`, filled in `Graph::load()` and read in `Graph::resolve()` | Every request names places by id (`room_gmcs314`, `GMCS601`, a building id). The hash table turns an id into its array index in O(1) average time instead of scanning 12,818 nodes. The schedule endpoint also uses it to check each class name. |
| **Binary search tree** (`ScheduleBinarySearchTree`) | Built in `next_schedule_class()` in `cpp/server.cpp` for `GET /api/schedule/next` | Classes can be entered in any order. Each `insert()` places a class by start time (ties keep entry order), and `next_at_or_after(now)` walks one root-to-leaf path to find the earliest class at or after the current time. That class is then routed with A*. `in_order()` returns the whole schedule sorted. The tree isn't balanced, which is fine for a day's handful of classes. |
| **Graph** (weighted, undirected, adjacency lists) | `Graph` class: `adjacency_all_` is a `std::vector<std::vector<int>>` of edge indexes per node | The campus is 12,818 points (walkways, stairs, doors, rooms, restrooms, buildings) joined by 28,931 edges weighted in seconds. Adjacency lists store only real connections, and keeping edge indexes (not just neighbors) handles two edges between the same pair, such as stairs and an elevator. Step-free mode skips disallowed edges with `Graph::edge_allowed()` during the search, so no second copy of the graph is needed. |

Supporting structures:
- **Stack:** `std::vector` used as a stack in `Graph::largest_component()`, an iterative depth-first search. It finds the main walkway network, so `Graph::snap()` never puts a GPS point on a walkway piece that isn't connected to the rest of campus.
- **Ordered maps and sets:** `std::map` for JSON objects and URL query parameters, and `std::set` for the place types served by `/api/places`.

## Representative tests and sample runs

### Tests

| Test | What it checks | Result |
|---|---|---|
| `cpp/tests/test_data_structures.cpp` | One group per required structure. **List:** 206 route paths start and end at the right nodes, every hop is a real edge, and hop times add up to the total. **Queue:** A* gives exactly the same time as an independent Dijkstra on 1,566 routes, and the heuristic never overestimates on 126,080 node/goal pairs. **Hash table:** all 12,818 ids map back to their own index, label lookup ignores case, and unknown names raise an error. **BST:** edge cases (before the first class, exact start time, between classes, after the last, equal start times), plus 500 random classes and 1,000 queries compared with a linear scan. **Graph:** all 389 destinations reachable in both modes, step-free routes use no stairs, and 60 random GPS points snap onto the main network and route successfully. | 128,340 of 128,340 checks pass |
| `cpp/tests/test_backend.cpp` | Schedule tree on 3 classes, graph size, normal vs step-free route, every edge time positive | passes |
| `cpp/tests/test_server.cpp` | GPS snapping near GMCS; step-free route from the Transit Center | passes |
| `tests/test_frontend.js` | Directions for all 778 offline routes: step times add up, start and arrive lines, up/down matches floors, no stairs in step-free routes, GMCS entered between floors 2 and 3, floor diagrams | 10 of 10 pass |

The C++ tests use `assert()`. They start with `#undef NDEBUG`, so the checks still run in Release builds, which would otherwise remove every `assert`.

### Sample runs (in `samples/`)

**Schedule → binary search tree → A*** (`samples/api_runs.txt`). The classes are entered out of order; the current time is 9:30:

```text
GET /api/schedule/next?start=GMCS601&now=09:30
    &schedule=[{"class":"GMCS333","time":"10:00"},{"class":"GMCS601","time":"11:00"},{"class":"GMCS314","time":"9:00 AM"}]
-> next_class: GMCS333 at 10:00   (in-order: GMCS314 9:00 AM, GMCS333 10:00, GMCS601 11:00)
   route: GMCS601 -> room_gmcs333, 38 s
now=13:00 -> found: false, "There are no remaining classes at or after the current time."
now=25:00 -> HTTP 400 "24-hour schedule times must use an hour from 00 to 23."
```

**A* from the command line** (`samples/cli_runs.txt`):

```text
$ gmcs_route GMCS601 GMCS333                 -> 38 s (stairs)
$ gmcs_route --accessible GMCS601 GMCS333    -> 60 s (elevator)
$ gmcs_route building_013_transit_center_entrance_anchor room_gmcs314   -> full campus route
$ gmcs_route GMCS601 GMCS999                 -> error: Unknown node 'GMCS999' (exit code 2)
```

**What the user sees** (`samples/directions_runs.txt`), from a GPS point near the Student Union to GMCS 314:

```text
1. Walk to the nearest path (50 ft)              (~11 s)
2. Head north for 190 ft                         (~42 s)
   ... turn-by-turn along the walkways ...
9. Enter Geology Math and Computer Science (GMCS) at the GMCS entrance  [Between floors 2 and 3]
10. Take the stairs up to floor 3                (~17 s)   (step-free: "Take the elevator up to floor 3", ~24 s)
11. Arrive at GMCS 314  [Floor 3]
```

| File | Contents |
|---|---|
| `samples/test_output.txt` | Full output of all four test programs |
| `samples/cli_runs.txt` | Six router runs: normal, step-free, campus-wide, case-insensitive label, unknown node |
| `samples/api_runs.txt` | Every endpoint: health, route, GPS start (step-free), nearest restroom, schedule (next class / none left / bad time), 400 and 404 errors |
| `samples/directions_runs.txt` | The directions the app shows for five routes |
| `samples/screenshots/` | Route on the campus map; GMCS floors with ground level; schedule input; schedule → next-class route; step-by-step indoors; phone |
