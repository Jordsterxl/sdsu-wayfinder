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

Prebuilt C++ executables are also included in `cpp\bin` for immediate use.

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

Run the C++ and frontend smoke tests:

```powershell
cpp\bin\test_backend.exe
cpp\bin\test_server.exe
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
│   └── tests/
├── frontend/
├── samples/
└── tests/test_frontend.js
```

To configure compiler variables for every Windows user, run
`cpp\set_machine_env.ps1` from an Administrator PowerShell. A non-admin
account can use the compiler through the Visual Studio Developer Command
Prompt, but cannot edit machine-wide environment variables.

## Required data structures

- **Lists:** `std::vector` stores graph nodes, edges, A* paths, schedule rows,
  and JSON arrays. It is used when ordered, indexable collections are needed.
- **Queue:** A* uses `std::priority_queue` as its open set. The lowest estimated
  route cost is removed first, so the queue drives shortest-path exploration.
- **Hash table:** `std::unordered_map` maps graph node IDs to integer indexes.
  This makes place lookup fast when the user enters a room or building name.
- **Binary search tree:** `ScheduleBinarySearchTree` in
  `cpp/include/wayfinder_core.hpp` stores schedule entries ordered by start
  time. `/api/schedule/next` searches it with the current time to select the
  next class.
- **Graph:** `Graph` stores the campus nodes, weighted edges, and adjacency
  lists loaded from `backend/sdsu_campus_graph.json`. A* searches this graph.

## Representative tests and sample runs

Run the compiled smoke tests from the project root:

```powershell
cpp\bin\test_backend.exe
cpp\bin\test_server.exe
node tests\test_frontend.js
```

Expected output includes:

```text
backend C++ smoke tests passed
server C++ routing/snap smoke tests passed
10 passed, 0 failed
```

Run a normal and step-free A* route:

```powershell
cpp\bin\gmcs_route.exe GMCS601 GMCS333
cpp\bin\gmcs_route.exe --accessible GMCS601 GMCS333
```

Test the schedule BST and schedule-to-A* endpoint while the server is running:

```powershell
$schedule = '[{"class":"GMCS333","time":"10:00"},{"class":"GMCS601","time":"11:00"}]'
$encoded = [uri]::EscapeDataString($schedule)
Invoke-RestMethod "http://localhost:8000/api/schedule/next?start=GMCS601&now=09%3A30&schedule=$encoded&accessible=1"
```

The representative schedule request selects `GMCS333` at `10:00` and returns
its A* route, estimated seconds, path nodes, and accessible-mode status.
