"""Fix four problems in the campus graph (backend/sdsu_campus_graph.json).

Run once from the project folder, after tools/osm_extract.py:
    python tools/fix_graph.py
It records what it did under "fixes_applied" and refuses to run twice.

1. Every known door is used.
   The v0.3 graph lists 122 mapped doors, but each building was linked to
   only one of them. Every door with a parent_building is now linked to it.

2. OpenStreetMap footpaths are added (tools/osm_campus.json).
   The v0.3 walkways come only from SDSU's accessible-route map, so ordinary
   paths, stairs and service lanes were missing, and 1 trip in 4 between
   buildings walked more than twice the straight-line distance. Footpaths are
   split into points at most 5 m apart and joined to the SDSU walkways
   wherever the two come within 3 m (ground level only, never on a bridge or
   in a tunnel). Where a ground-level footpath crosses another footpath or an
   SDSU walkway without a shared point, a junction is added at the crossing.
   Steps take twice as long as level ground and are never used in step-free
   mode.

3. Real doors from OpenStreetMap are added (tools/osm_campus.json).
   SDSU's map lists only accessible entrances, so big buildings looked like
   they had one door. The Student Union had a single door on its far side,
   which sent routes from the south around half of campus. Each door is linked
   to the nearest walkway point. Step-free mode does not use these doors
   unless OpenStreetMap tags them wheelchair=yes, because only SDSU's own
   entrances are confirmed accessible.

4. No estimated edge is faster than walking.
   80 restroom-to-door estimates were a flat 12 s even for doors 130 m away
   (about 11 m/s), so routes "cut through" buildings. Every estimated edge is
   raised to at least straight-line distance / 1.37 m/s. Mapped walkways are
   already distance-based and are left alone. building_entry edges are not
   walks (a building's own node sits at its centre and the router never
   passes through it), so they are left alone too.

Map data from OpenStreetMap is (c) OpenStreetMap contributors, ODbL.
"""

import json
import math
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GRAPH = os.path.join(ROOT, "backend", "sdsu_campus_graph.json")
OSM = os.path.join(ROOT, "tools", "osm_campus.json")
WALK = 1.37            # m/s, the graph's walking speed
STAIRS_SPEED = WALK / 2
ENTRY_SECONDS = 4.0    # same constant the v0.3 graph uses for building_entry
STEP = 5.0             # m; footpaths get a point at least every 5 m
JOIN = 3.0             # m; footpath points this close to an SDSU walkway point are joined
MAX_DOOR_TO_PATH = 30  # m; a door farther than this from any walkway is skipped
ORIGIN = (32.7765, -117.0720)  # the graph's x/y origin (see "coordinate_system")

# GMCS and its Annex share one OpenStreetMap outline, and GMCS's entrance
# levels (ground level between floors 2 and 3) were modelled by hand.
SKIP_BUILDINGS = {"046", "053"}
# OpenStreetMap names that differ completely from SDSU's.
ALIASES = {"034": "infodome"}
STOP = {"hall", "building", "center", "centre", "the", "of", "and", "sdsu", "college", "west", "east",
        "north", "south", "annex", "structure"}


def meters(a_lat, a_lng, b_lat, b_lng):
    p1, p2 = math.radians(a_lat), math.radians(b_lat)
    dp, dl = p2 - p1, math.radians(b_lng - a_lng)
    h = math.sin(dp / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 2 * 6371000 * math.asin(math.sqrt(min(1.0, h)))


def local_xy(lat, lng):
    return (round((lng - ORIGIN[1]) * 111320 * math.cos(math.radians(ORIGIN[0])), 3),
            round((lat - ORIGIN[0]) * 111320, 3))


def words(text):
    return {w[:-1] if w.endswith("s") else w for w in re.findall(r"[a-z]+", text.lower())} - STOP


def initials(text):
    return "".join(w[0] for w in re.findall(r"[A-Za-z]+", text) if w.lower() not in {"of", "and", "the"}).lower()


def names_agree(code, sdsu_label, osm_name):
    if ALIASES.get(code) == osm_name.lower():
        return True
    if words(sdsu_label) & words(osm_name):
        return True
    short = re.sub(r"\(.*?\)", "", sdsu_label).strip()
    return short.lower() == initials(osm_name) or initials(short) == initials(osm_name)


def side_of(b, lat, lng):
    """Compass side of a building that a door is on: 'north', 'southwest', ..."""
    dx = (lng - b["lng"]) * math.cos(math.radians(b["lat"]))
    dy = lat - b["lat"]
    names = ["east", "northeast", "north", "northwest", "west", "southwest", "south", "southeast"]
    return names[int(((math.degrees(math.atan2(dy, dx)) + 22.5) % 360) // 45)]


class Grid:
    """Points bucketed into ~5 m cells, for 'what is near here' lookups."""

    def __init__(self, cell=0.00005):
        self.cell, self.cells = cell, {}

    def add(self, node):
        key = (int(node["lat"] / self.cell), int(node["lng"] / self.cell))
        self.cells.setdefault(key, []).append(node)

    def near(self, lat, lng, radius_m):
        r = int(radius_m / 5.0) + 1
        cx, cy = int(lat / self.cell), int(lng / self.cell)
        best, best_d = None, radius_m
        for i in range(cx - r, cx + r + 1):
            for j in range(cy - r, cy + r + 1):
                for n in self.cells.get((i, j), ()):
                    d = meters(lat, lng, n["lat"], n["lng"])
                    if d <= best_d:
                        best, best_d = n, d
        return best, best_d


def main():
    g = json.loads(open(GRAPH, encoding="utf-8").read())
    if g.get("fixes_applied"):
        sys.exit("Already fixed (" + ", ".join(g["fixes_applied"]) + "); nothing to do.")
    osm = json.load(open(OSM, encoding="utf-8"))
    nodes = {n["id"]: n for n in g["nodes"]}
    linked = {(e["source"], e["target"]) for e in g["edges"]} | {(e["target"], e["source"]) for e in g["edges"]}
    report = []

    def add_edge(a, b, seconds, kind, accessible, note):
        g["edges"].append({"source": a, "target": b, "seconds": round(seconds, 3), "kind": kind,
                           "accessible": accessible, "geometry_confidence": note,
                           "added_by": "tools/fix_graph.py"})
        linked.update({(a, b), (b, a)})

    # ---------------------------------------------------------------- 1. all known doors
    added = 0
    for n in list(g["nodes"]):
        b = n.get("parent_building")
        if n["type"] in ("entrance", "entrance_anchor") and b in nodes and (b, n["id"]) not in linked:
            add_edge(b, n["id"], ENTRY_SECONDS, "building_entry", None, "inferred indoor connector")
            added += 1
    report.append(f"1. linked {added} more mapped doors to their buildings")

    # ---------------------------------------------------------------- 2. OpenStreetMap footpaths
    sdsu_walk = Grid()
    for n in g["nodes"]:
        if n["type"] == "outdoor_path":
            sdsu_walk.add(n)
    osm_nodes, ground, level_ok = {}, set(), {}

    def osm_point(nid, lat, lng, way, highway):
        if nid not in osm_nodes:
            x, y = local_xy(lat, lng)
            osm_nodes[nid] = {"id": nid, "label": "OpenStreetMap path", "type": "outdoor_path", "floor": 0,
                              "x": x, "y": y, "lat": round(lat, 8), "lng": round(lng, 8), "accessible": False,
                              "coordinate_source": f"OpenStreetMap way {way} ({highway})",
                              "coordinate_confidence": "mapped (OpenStreetMap)"}
        return osm_nodes[nid]

    paths = stairs = 0
    ground_segments = []      # (way, a, b, [chain points]) for the crossing repair below
    for w in osm["walkways"]:
        steps = w["highway"] == "steps"
        step_free = not steps and w["wheelchair"] != "no"
        pts = w["nodes"]
        for (ida, la, ga), (idb, lb, gb) in zip(pts, pts[1:]):
            d = meters(la, ga, lb, gb)
            k = max(1, math.ceil(d / STEP))
            chain = [osm_point(f"osm_n{ida}", la, ga, w["way"], w["highway"])]
            for i in range(1, k):
                f = i / k
                chain.append(osm_point(f"osm_n{ida}_{idb}_{i}", la + (lb - la) * f, ga + (gb - ga) * f,
                                       w["way"], w["highway"]))
            chain.append(osm_point(f"osm_n{idb}", lb, gb, w["way"], w["highway"]))
            for a, b in zip(chain, chain[1:]):
                if (a["id"], b["id"]) in linked or a["id"] == b["id"]:
                    continue
                seg = meters(a["lat"], a["lng"], b["lat"], b["lng"])
                add_edge(a["id"], b["id"], seg / (STAIRS_SPEED if steps else WALK),
                         "osm_stairs_walk" if steps else "osm_walk", step_free,
                         f"OpenStreetMap way {w['way']} ({w['highway']}), {seg:.1f} m")
                stairs += steps
                paths += not steps
            if not w["not_ground_level"]:
                ground_segments.append((w["way"], (la, ga), (lb, gb), chain))
            for p in chain:
                if not w["not_ground_level"]:
                    ground.add(p["id"])
                if step_free:
                    level_ok[p["id"]] = True
    for nid, n in osm_nodes.items():
        n["accessible"] = bool(level_ok.get(nid))
        g["nodes"].append(n)
        nodes[nid] = n
    joins = 0
    for nid in sorted(ground):
        n = osm_nodes[nid]
        other, d = sdsu_walk.near(n["lat"], n["lng"], JOIN)
        if other is not None and (nid, other["id"]) not in linked:
            add_edge(nid, other["id"], max(0.1, d / WALK), "osm_path_join",
                     bool(n["accessible"] and other.get("accessible", True)),
                     f"OpenStreetMap point within {JOIN:.0f} m of an SDSU walkway point ({d:.1f} m)")
            joins += 1
    # Ground-level footpaths that cross another footpath or an SDSU walkway
    # without sharing a point: join the nearest points of the two there.
    n_osm_segments = len(ground_segments)
    for e in g["edges"]:
        if e["kind"] in ("mapped_accessible_walk", "mapped_nonaccessible_walk"):
            a, b = nodes[e["source"]], nodes[e["target"]]
            ground_segments.append(("sdsu", (a["lat"], a["lng"]), (b["lat"], b["lng"]), [a, b]))
    def crosses(p1, p2, q1, q2):
        def side(a, b, c):
            return (b[1] - a[1]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[1] - a[1])
        d1, d2, d3, d4 = side(q1, q2, p1), side(q1, q2, p2), side(p1, p2, q1), side(p1, p2, q2)
        return d1 * d2 < 0 and d3 * d4 < 0
    buckets = {}
    cell = 0.0002
    for idx, (_, a, b, _) in enumerate(ground_segments):
        for i in range(int(min(a[0], b[0]) / cell), int(max(a[0], b[0]) / cell) + 1):
            for j in range(int(min(a[1], b[1]) / cell) - 1, int(max(a[1], b[1]) / cell) + 1):
                buckets.setdefault((i, j), []).append(idx)
    crossings, done = 0, set()
    for members in buckets.values():
        for x in range(len(members)):
            for y in range(x + 1, len(members)):
                i, j = members[x], members[y]
                if (i, j) in done or (i >= n_osm_segments and j >= n_osm_segments):
                    continue  # SDSU-SDSU pairs are the original data's business
                done.add((i, j))
                wa, a1, a2, ca = ground_segments[i]
                wb, b1, b2, cb = ground_segments[j]
                if not crosses(a1, a2, b1, b2) or {p["id"] for p in ca} & {p["id"] for p in cb}:
                    continue
                pa, pb = min(((u, v) for u in ca for v in cb),
                             key=lambda uv: meters(uv[0]["lat"], uv[0]["lng"], uv[1]["lat"], uv[1]["lng"]))
                if (pa["id"], pb["id"]) in linked:
                    continue
                d = meters(pa["lat"], pa["lng"], pb["lat"], pb["lng"])
                step_free = lambda q: bool(level_ok.get(q["id"])) if q["id"].startswith("osm_") else bool(q.get("accessible", True))
                add_edge(pa["id"], pb["id"], max(0.1, d / WALK), "osm_crossing_join", step_free(pa) and step_free(pb),
                         f"ground-level paths ({wa}, {wb}) cross here without a shared point ({d:.1f} m)")
                crossings += 1
    report.append(f"2. added {len(osm_nodes)} OpenStreetMap footpath points ({paths} path and {stairs} stair "
                  f"segments), joined to SDSU walkways at {joins} places, {crossings} unjoined crossings repaired")

    # ---------------------------------------------------------------- 3. OpenStreetMap doors
    # Doors must join the main connected walkway network.
    adj = {}
    for e in g["edges"]:
        if nodes[e["source"]]["type"] == "outdoor_path" and nodes[e["target"]]["type"] == "outdoor_path":
            adj.setdefault(e["source"], []).append(e["target"])
            adj.setdefault(e["target"], []).append(e["source"])
    seen, main_net = set(), []
    for start in adj:
        if start in seen:
            continue
        comp, stack = [], [start]
        seen.add(start)
        while stack:
            u = stack.pop()
            comp.append(u)
            for v in adj[u]:
                if v not in seen:
                    seen.add(v)
                    stack.append(v)
        if len(comp) > len(main_net):
            main_net = comp
    walkway = Grid()
    for i in main_net:
        walkway.add(nodes[i])

    by_code = {re.match(r"building_(\d+)_", n["id"]).group(1): n for n in g["nodes"] if n["type"] == "building"}
    claims, skipped = {}, []
    for code, ref, osm_name, found in osm["doors"]:
        b = by_code.get(code)
        if b is None or code in SKIP_BUILDINGS:
            skipped.append(f"{code} (hand-modelled)" if code in SKIP_BUILDINGS else f"{code} (no such building)")
            continue
        if not names_agree(code, b["label"], osm_name):
            skipped.append(f"{b['label']} -> OpenStreetMap '{osm_name}' (names disagree)")
            continue
        for lat, lng, kind in found:
            claims.setdefault((lat, lng), []).append((meters(b["lat"], b["lng"], lat, lng), code, kind, ref))
    new_doors = far = 0
    per_building, per_side = {}, {}
    for (lat, lng), owners in sorted(claims.items()):
        _, code, kind, ref = min(owners)  # a door on a shared wall goes to the nearer building
        b = by_code[code]
        steps = "S" in kind.split(":")[0]
        wheelchair = kind.endswith(":yes")
        path, d = walkway.near(lat, lng, MAX_DOOR_TO_PATH)
        if path is None:
            far += 1
            continue
        k = per_building.get(code, 0) + 1
        per_building[code] = k
        door_id = f"osm_door_{code}_{k}"
        side = side_of(b, lat, lng)
        per_side[(code, side)] = per_side.get((code, side), 0) + 1
        nth = per_side[(code, side)]
        x, y = local_xy(lat, lng)
        floor = b.get("entry_floor", 1.0)
        door = {"id": door_id, "label": f"{b['label']} {side} door{f' {nth}' if nth > 1 else ''} (OpenStreetMap)",
                "type": "entrance",
                "floor": floor, "entry_floor": floor, "x": x, "y": y, "lat": lat, "lng": lng,
                "parent_building": b["id"],
                "accessibility": "wheelchair=yes (OpenStreetMap)" if wheelchair else "unknown",
                "coordinate_source": ("OpenStreetMap entrance=* on building outline " if kind.startswith("E")
                                      else "OpenStreetMap footpath meets building outline ") + ref,
                "coordinate_confidence": "mapped (OpenStreetMap)"}
        g["nodes"].append(door)
        nodes[door_id] = door
        add_edge(b["id"], door_id, ENTRY_SECONDS, "building_entry", bool(wheelchair), "inferred indoor connector")
        add_edge(door_id, path["id"], max(0.5, d / WALK), "osm_door_to_path", bool(wheelchair) and not steps,
                 f"straight line to the nearest walkway point, {d:.1f} m")
        new_doors += 1
    report.append(f"3. added {new_doors} OpenStreetMap doors to {len(per_building)} buildings"
                  + (f" ({far} skipped: no walkway within {MAX_DOOR_TO_PATH} m)" if far else ""))
    report.extend("   skipped: " + s for s in skipped)

    # ---------------------------------------------------------------- 4. walking-speed floor
    capped = 0
    for e in g["edges"]:
        a, b = nodes.get(e["source"]) or {}, nodes.get(e["target"]) or {}
        if e["kind"] == "building_entry" or e["kind"].startswith(("mapped_", "osm_")):
            continue
        if a.get("lat") is None or b.get("lat") is None or "building" in (a.get("type"), b.get("type")):
            continue
        d = meters(a["lat"], a["lng"], b["lat"], b["lng"])
        floor = math.ceil(d / WALK * 10) / 10
        if e["seconds"] < floor - 0.05:  # ignore rounding-level differences
            e["seconds_before_walking_speed_floor"] = e["seconds"]
            e["seconds"] = floor
            capped += 1
    report.append(f"4. raised {capped} estimated edges to walking speed (distance / {WALK} m/s)")

    g["version"] = "0.4-all-doors-osm-paths-osm-doors-walking-speed-floor"
    g["fixes_applied"] = ["every mapped door linked", "OpenStreetMap footpaths added", "OpenStreetMap doors added",
                          "walking-speed floor on estimates"]
    g["assumptions"]["openstreetmap"] = ("Extra footpaths, stairs and doors come from OpenStreetMap, (c) OpenStreetMap "
                                         "contributors, ODbL (tools/osm_campus.json, tools/fix_graph.py). Only SDSU's own "
                                         "doors and OpenStreetMap wheelchair=yes doors are used in step-free mode.")
    g["assumptions"]["walking_speed_floor"] = ("No estimated indoor edge is faster than straight-line distance / "
                                               "1.37 m/s (tools/fix_graph.py).")
    if isinstance(g.get("sources"), list):
        g["sources"].append({"name": "OpenStreetMap", "url": "https://www.openstreetmap.org/copyright",
                             "license": "ODbL", "used_for": "footpaths, stairs and building doors"})
    with open(GRAPH, "w", encoding="utf-8") as f:
        f.write(json.dumps(g, indent=2, ensure_ascii=False))
    print("\n".join(report))
    print(f"graph now has {len(g['nodes'])} nodes and {len(g['edges'])} edges")


if __name__ == "__main__":
    main()
