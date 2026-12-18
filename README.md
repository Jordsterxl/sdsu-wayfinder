# SDSU Wayfinder

**Fastest walking route to any SDSU classroom, including the indoor part.**
A C++17 server loads a 22,990-node map of San Diego State's campus, finds the
fastest route with A* (or a step-free route that avoids every stair), and a
browser app shows it on a map with turn-by-turn and floor-by-floor directions.

**Built by Hakim Fazli and Dashell Finn**, for our CS 210 final project. The campus graph was
built from SDSU's public map data and extended with footpaths and doors from
OpenStreetMap (see [Map data](#map-data)); the C++ server, data structures,
frontend and tests are in this repository.

---

## Features

- **Route to any room, building or restroom.** Search "GMCS 314", "LH", or
  "Love Library" and get the fastest path from your GPS position, a point you
  click, or any building.
- **Indoor directions.** Routes continue inside: which entrance, which floor it
  enters on (GMCS is entered *between* floors 2 and 3), stairs or elevator,
  then the room.
- **Step-free mode.** One switch removes every stair and step edge; routes use
  ramps and elevators instead.
- **Plan from my schedule.** Enter your classes in any order; the server finds
  the next class after the current time and routes you there.
- **Nearest restroom** from wherever you are, by walking time (not distance).
- **Fast repeat trips.** Recent routes are answered from an in-memory cache.
- **Works offline** with a built-in snapshot (routes from the Transit Center)
  when the server is not running.
- **Clear errors.** Every bad request gets an HTTP status code and a message
  saying what to fix.

## Build

Requirements: a C++17 compiler (Visual Studio 2019+ / g++ 9+ / clang 10+),
CMake 3.16+. Node.js 18+ only for the frontend test.

**Windows (Visual Studio Build Tools, from the project folder):**

```powershell
cmake -S cpp -B cpp/build
cmake --build cpp/build --config Release
```

Executables land in `cpp\build\Release\`. Prebuilt copies are in `cpp\bin`;
after changing any C++ file, rebuild and copy the new `.exe` files from
`cpp\build\Release` into `cpp\bin`.

**Linux / macOS:**

```bash
cmake -S cpp -B cpp/build -DCMAKE_BUILD_TYPE=Release
cmake --build cpp/build -j
```

Executables land in `cpp/build/`.

## Run

```powershell
cpp\build\Release\wayfinder_server.exe --port 8000      # Linux/macOS: cpp/build/wayfinder_server --port 8000
```

Open **http://localhost:8000**. The server prints its worker count and search
index size on start-up. Options: `--port N`, `--host 0.0.0.0` (allow other
devices on your network), `--graph file.json`, `--frontend folder`.

## Usage

### Web app

1. Type a destination in **To**, e.g. `GMCS 314`, `lh`, `library`, `restroom`.
2. **From** defaults to your location. You can instead pick a building or
   choose a point on the map.
3. Read the summary (time, distance, inside/outside split), or press
   **Start step-by-step**.
4. **Inside GMCS** (or the building you're heading to) shows the floor stack
   with the entrance level and your route.
5. **Plan from my schedule**: add rows like `GMCS333 · 10:00`, set the current
   time, and press **Route to next class**.

GPS needs `https` or `localhost`.

`GPS_OFFSET_METERS` in `frontend/js/config.js` shifts "My location" by a fixed
amount. It is set to `{ north: -115, east: 10 }` (115 m south, 10 m east) to
correct the laptop used for the demo, whose location read about that far off. Set
both values to 0 on a device with accurate GPS, such as a phone.

### Command-line router

```powershell
cpp\build\Release\gmcs_route.exe GMCS601 GMCS333                # fastest (stairs allowed)
cpp\build\Release\gmcs_route.exe --accessible GMCS601 GMCS333   # step-free
```

Prints the route as JSON. Unknown places print an error and exit with code 2.

### End-to-end demo (`cpp/main.cpp`)

```powershell
cpp\build\Release\wayfinder_demo.exe --now 09:30
```

Runs one student's day through the whole system: finds each class room
(hash table), sorts the schedule (BST), picks the next class (BST ceiling
search), searches for it (binary search + merge sort), routes there from Maya
Hall (A*, normal and step-free) and asks again (LRU cache hit). Sample output:
`samples/demo_run.txt`.

### HTTP API (all `GET`)

| Endpoint | Purpose |
|---|---|
| `/api/route?start=<id or lat,lng>&goal=<id>[&accessible=1]` | Fastest route. Adds `"cached": true` when served from the route cache |
| `/api/search?q=<text>[&limit=8]` | Ranked place suggestions |
| `/api/nearest?start=...&type=restroom[&accessible=1]` | Fastest reachable place of that type |
| `/api/schedule/next?start=...&now=HH:MM&schedule=<JSON array>` | Next class and the route to it |
| `/api/places` | Every searchable place |
| `/api/health` | Status, route-cache hits/misses, worker count |

Errors: missing or invalid input → **400**; unknown place, no route or
missing file → **404**; non-GET → **405**; server overloaded → **503**.
The body is always `{"error": "what went wrong"}`.

## Data structures

Every structure has a job the app can't do without. Unless noted, they live in
`cpp/include/`.

| Structure | Where | Why this structure |
|---|---|---|
| **Array** (`std::vector`) | `Graph::nodes_`, `edges_`; A*'s `distance[]` / `previous[]`; `Route::path` | Each node gets an integer index, so A* keeps its per-node data in arrays with O(1) access. The route is rebuilt by following `previous[]` back from the goal. |
| **Hash table** (`std::unordered_map`) | `Graph::node_index_` (id → index); `LruCache::index_` (key → list node); search de-duplication | Every request names places by id. One average-O(1) lookup instead of scanning 22,990 nodes. |
| **Graph** (weighted, undirected, adjacency lists) | `Graph::adjacency_all_` (edge indexes per node) and `Graph::arcs_[mode]` (neighbour, seconds) | The campus *is* a graph: 22,990 points joined by 41,848 edges weighted in seconds. Adjacency lists store only real connections, O(V + E) memory. A separate compact list per mode (standard / step-free) keeps the routing loop tight and skips stairs without a runtime check. |
| **Priority queue** (binary min-heap, `std::priority_queue` + `std::greater`) | `Graph::shortest_path()`: the A* open set | A* must always expand the node with the lowest *time so far + estimate*. The heap gives that in O(log n). Outdated entries are skipped when popped ("lazy deletion") instead of searched for. |
| **Binary search tree** (`ScheduleBinarySearchTree`, hand-written) | `next_schedule_class()` for `/api/schedule/next` | Classes arrive in any order. Insert places each class by start time; `next_at_or_after(now)` is a *ceiling* search down one root-to-leaf path; in-order traversal returns the sorted schedule. |
| **Linked list** (doubly linked, hand-written) | `LruCache` in `containers.hpp`, used by `/api/route` | The list keeps cached routes in recency order. Moving a hit to the front and evicting the oldest from the back are O(1) pointer changes. The hash table finds the list node in O(1). An array would need O(n) shifting. |
| **Queue** (FIFO, `std::queue` in `WorkQueue`) | `server.cpp`: accepted connections waiting for a worker thread | Requests are served in arrival order by a fixed pool of worker threads. The queue is bounded; when full, the server answers 503 instead of creating unlimited threads. |
| **Stack** (`std::vector` used as a stack) | `Graph::largest_component()`: iterative depth-first search | Finds the main connected walkway network once at start-up, so a GPS point is never snapped onto an isolated path fragment that no route can leave. An explicit stack avoids recursion depth limits on 22,990 nodes. |
| **Sorted array** (`PlaceSearchIndex::keys_`) | `place_search.hpp` | 509 search keys (room numbers, room digits, building codes and names), sorted once so prefix lookups can use binary search. |

Also used: `std::map` (JSON objects, URL parameters) and `std::set` (allowed
place types).

## Algorithms

| Algorithm | Where | Notes |
|---|---|---|
| **A\* search** | `Graph::shortest_path()` | Heuristic = straight-line distance ÷ the fastest speed any edge allows. It never overestimates, so the route is the true fastest. A building's own node is a start or end only, never a shortcut between its doors. Verified equal to Dijkstra on 1,468 routes; settles 2.9× fewer nodes. |
| **Depth-first search** | `Graph::largest_component()` | Iterative, explicit stack. |
| **Binary search** | `algo::lower_bound_index()` (`algorithms.hpp`) | Finds where a typed prefix starts in the sorted search keys. |
| **Merge sort** (stable) | `algo::merge_sort()` | Sorts the search keys, ranks search results (score, then natural label order: GMCS 2 before GMCS 10), and orders nearest-restroom candidates by distance. |
| **BST ceiling search** | `ScheduleBinarySearchTree::next_at_or_after()` | Earliest class at or after "now". |
| **LRU eviction** | `LruCache::put()` | Drops the least recently used route when the 256-entry cache is full. |
| **Linear scans** (where they're the right tool) | `Graph::snap()`, search substring fallback | Nearest walkway to a GPS point: one pass over about 22,000 walkway points (0.6 ms). Substring matches (e.g. "lib" inside "Love Library") can't use a prefix index. |

### Complexity (V = 22,990 nodes, E = 41,848 edges, K = 509 search keys)

| Operation | Time | Space |
|---|---|---|
| Route (A*) | O((V + E) log V) worst case | O(V) |
| Route, cache hit | O(1) average + copying the response | O(capacity) |
| Id → node | O(1) average | O(V) |
| Next class (BST, n classes) | O(h): O(log n) average, O(n) worst (unbalanced) | O(n) |
| Place search (m matches, P = 389 places) | O(log K + m) for prefix matches; O(P) substring fallback; ranking O(m log m) | O(K) |
| Main network (DFS, start-up) | O(V + E) | O(V) |
| GPS snap | O(V) | O(1) |

Measured on the test machine (`cpp/build/benchmark`, full output in
`samples/test_output.txt`):

| What | Time |
|---|---|
| `/api/route`, first request (A* + JSON) | 1.5 ms |
| `/api/route`, repeated request (LRU cache hit) | 0.007 ms |
| A* vs Dijkstra (same heap, no estimate) | 0.40 ms vs 0.88 ms (3,190 vs 9,369 nodes settled) |
| Next class: BST vs linear scan (10,000 classes) | 0.12 µs vs 28 µs |
| Place search: binary-search index vs scoring every place | 21 µs vs 33 µs |
| Load graph + build all structures | about 280 ms, once |

## Testing

```powershell
cd cpp\build
ctest -C Release --output-on-failure     # Linux/macOS: ctest --output-on-failure
cd ..\..
node tests\test_frontend.js
```

| Test | What it checks | Result |
|---|---|---|
| `cpp/tests/test_data_structures.cpp` | One section per structure and algorithm. A* = independent Dijkstra on 1,468 routes; heuristic admissible on 217,270 pairs; every id round-trips; BST vs linear scan (500 classes, 1,000 queries); all 389 destinations reachable; step-free routes use no stairs; DFS component = separate reachability search; LRU vs reference model (20,000 random operations); queue: 10,000 items, 4 producer and 3 consumer threads, each item once, in order; merge sort = `std::stable_sort` (heavy ties); binary search = `std::lower_bound`; indexed search = linear search on 13,488 queries | 219,423 / 219,423 |
| `cpp/tests/test_server.cpp` | Every endpoint through the real request handler: route + cache hit, GPS start, search, nearest, schedule. Plus **25 error cases** (missing/invalid parameters, unknown rooms, malformed JSON, invalid times, bad URL encoding, path traversal, wrong method, far-away GPS) and 200 concurrent requests from 8 threads | 44 / 44 |
| `cpp/tests/test_backend.cpp` | Graph size and types, normal vs step-free route, positive edge times, schedule tree | pass |
| `cpp/main.cpp` (ctest `end_to_end_demo`) | One whole run: schedule → BST → search → A* → cache | pass |
| `tests/test_frontend.js` | Directions for all 778 offline routes (times add up, floors, no stairs in step-free mode), floor diagrams | 10 / 10 |

The C++ tests start with `#undef NDEBUG` so checks stay on in Release builds.
They were also run under AddressSanitizer, UndefinedBehaviorSanitizer and
ThreadSanitizer with no reports.

## Sample runs (`samples/`)

| File | Contents |
|---|---|
| `api_runs.txt` | Every endpoint, including a cache miss then hit, search, schedule, and 9 error responses |
| `cli_runs.txt` | Command-line router: normal, step-free, campus-wide, unknown room, missing argument |
| `test_output.txt` | Output of `ctest`, all C++ test programs and the benchmark |
| `demo_run.txt` | Output of the end-to-end demo (`cpp/main.cpp`) |
| `directions_runs.txt` | The directions the app shows for six routes |
| `screenshots/` | Home, route on map, GMCS floors, indoor steps, map-point start, Library floors, phone, offline demo, schedule, search dropdown, Maya → Student Union |

## Report and slides (`docs/`)

| File | Contents |
|---|---|
| `SDSU Wayfinder - Technical Report.pdf` | 5-page technical report |
| `SDSU Wayfinder - Presentation.pptx` / `.pdf` | 5-slide presentation, with speaker notes |
| `source/report.html` | Editable source of the report: open it in Chrome and print to PDF (Letter, margins none, background graphics on) |
| `assignment13/` | Proposal & scaffold checkpoint: `Fazli_Hakim_Assignment13.pdf` and the Canvas post (`canvas_post.html`, paste into Canvas's HTML editor) |

## Project layout

```text
sdsu-wayfinder/
├── backend/sdsu_campus_graph.json   campus graph (22,990 nodes, 41,848 edges)
├── cpp/
│   ├── include/
│   │   ├── wayfinder_core.hpp       JSON parser, Graph, A*, DFS, schedule BST
│   │   ├── containers.hpp           LruCache (linked list + hash map), WorkQueue (FIFO)
│   │   ├── algorithms.hpp           merge sort, binary search
│   │   ├── place_search.hpp         sorted search index
│   │   └── server_core.hpp          HTTP request handling (all endpoints)
│   ├── main.cpp                     end-to-end demo (one schedule through every structure)
│   ├── server.cpp                   sockets + worker pool
│   ├── gmcs_route.cpp               command-line router
│   ├── build_demo_data.cpp          writes the offline snapshot
│   ├── tests/                       test_data_structures, test_server, test_backend, benchmark
│   ├── bin/                         prebuilt Windows executables
│   └── CMakeLists.txt
├── frontend/                        index.html, css/, js/ (Leaflet map UI)
├── tools/                           map-data repair: osm_extract.py, fix_graph.py, osm_campus.json
├── tests/test_frontend.js
├── samples/
└── docs/                            report, slides
```

## Map data

`backend/sdsu_campus_graph.json` started as our teammate's graph (v0.3) built
from SDSU's public map. Testing by hand found Maya Hall → Student Union taking
8 minutes on a loop past the Library. An audit of every building-to-building
trip showed why: each building had **one** door in the graph, walkways covered
only SDSU's accessible routes, and 80 indoor estimates were faster than walking
(up to 19 m/s). `tools/fix_graph.py` repairs this (v0.4):

1. links all 122 mapped doors to their buildings (not just one each);
2. adds 931 OpenStreetMap footpaths, stairs and service lanes (points every
   5 m or less), joined to SDSU's walkways where they meet or cross;
3. adds 90 doors from OpenStreetMap (tagged entrances, and places where a
   footpath meets a building's wall); step-free mode uses only SDSU's
   confirmed accessible doors and OpenStreetMap `wheelchair=yes` doors;
4. makes no estimated edge faster than walking (distance / 1.37 m/s).

| All 5,106 building pairs 150 m+ apart | v0.3 | v0.4 |
|---|---|---|
| Average route length ÷ straight line | 1.82× | 1.35× |
| Trips over 2× the straight line | 25.1% | 2.9% |
| Maya Hall → Student Union | 8 min 5 s | 3 min 2 s |

To regenerate: `python tools/osm_extract.py` (downloads the campus area), then
`python tools/fix_graph.py` on the v0.3 graph (it refuses to run twice).

Map data © [OpenStreetMap contributors](https://www.openstreetmap.org/copyright),
available under the Open Database License (ODbL).

## Known limitations

- **Indoor times are estimates.** SDSU publishes no floor plans, so room
  positions and indoor walking times are inferred. Most room floors come
  from the room number.
- **Some doors are inferred** from where an OpenStreetMap footpath meets a
  building's wall. GMCS and its Annex keep their hand-modelled doors.
- **The BST is unbalanced.** It's fine for a day's schedule. A red-black or
  AVL tree would guarantee O(log n).
- **GPS snapping scans all walkway nodes** (0.6 ms). A k-d tree would make it
  O(log n) if the map grew a lot.
- **The offline demo only has routes from the Transit Center.**
- **The server speaks basic HTTP/1.1 only**, with no TLS. For phone GPS over a
  network, put it behind an https proxy.

To set up compiler variables for every Windows user, run
`cpp\set_machine_env.ps1` from an Administrator PowerShell.
