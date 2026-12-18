# SDSU Wayfinder C++ implementation

This directory contains the complete C++17 runtime, graph loader, A* router,
HTTP bridge, offline snapshot builder, and smoke tests.

```powershell
cmake -S cpp -B cpp/build
cmake --build cpp/build --config Release
cpp\build\Release\wayfinder_server.exe --port 8000
```

Prebuilt executables are in `cpp\bin`.

The server exposes `GET /api/schedule/next`. Pass `start`, `now`, and a URL-
encoded JSON `schedule` array containing `{ "class": "GMCS601", "time":
"09:00" }` entries. The schedule is searched with the C++ binary search tree,
then the selected class is routed with A*.

Use `cpp\set_machine_env.ps1` from an Administrator PowerShell to add MSVC,
CMake, the Windows SDK, `CC`, `CXX`, `INCLUDE`, `LIB`, and `LIBPATH` to the
machine environment for all users.
