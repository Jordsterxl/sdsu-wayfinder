# SDSU Wayfinder: C++ part

See the main `README.md` for build, usage, data structures and tests.

| File | What it is |
|---|---|
| `include/wayfinder_core.hpp` | JSON parser, `Graph` (hash table + adjacency lists), A* (priority queue), DFS (stack), schedule binary search tree |
| `include/containers.hpp` | `LruCache` (hand-written doubly linked list + hash map), `WorkQueue` (bounded FIFO queue for the worker pool) |
| `include/algorithms.hpp` | Merge sort and binary search |
| `include/place_search.hpp` | Sorted search index used by `/api/search` |
| `include/server_core.hpp` | All HTTP endpoints and error handling, with no socket code, so the tests can call them directly |
| `main.cpp` | End-to-end demo: one schedule through hash table, BST, search, A* and the LRU cache (`wayfinder_demo`, also run by ctest) |
| `server.cpp` | Sockets, worker threads, start-up options |
| `gmcs_route.cpp` | Command-line router |
| `build_demo_data.cpp` | Writes `frontend/js/demo-data.js` (offline snapshot) |
| `tests/` | `test_data_structures`, `test_server`, `test_backend` (run with `ctest`, with the demo), `benchmark` |

```powershell
cmake -S cpp -B cpp/build
cmake --build cpp/build --config Release
cd cpp\build; ctest -C Release --output-on-failure
```

`set_machine_env.ps1` (run as Administrator) adds MSVC, CMake and the Windows
SDK to the machine environment for all users.
