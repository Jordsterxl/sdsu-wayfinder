"""Extract campus footpaths and building doors from OpenStreetMap.

    python tools/osm_extract.py              # downloads the campus area
    python tools/osm_extract.py map.json     # or uses a saved download

Writes tools/osm_campus.json, which tools/fix_graph.py reads. The data is
(c) OpenStreetMap contributors, Open Database License:
https://www.openstreetmap.org/copyright

Doors: for each building in the campus graph, the OpenStreetMap building
outline that contains its map point (or is within 25 m of it). Doors are
nodes tagged entrance=* on that outline (code E), plus ground-level footpaths
that end within 3 m of the outline or share a node with it (code P), which is
how OpenStreetMap paths usually meet a door. Candidates within 8 m are merged
and doors within 10 m of a door already in the graph are dropped. A suffix S
marks a door reached only by steps; ":yes" marks wheelchair=yes.
"""

import json
import math
import os
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GRAPH = os.path.join(ROOT, "backend", "sdsu_campus_graph.json")
OUT = os.path.join(ROOT, "tools", "osm_campus.json")
BBOX = "-117.0810,32.7700,-117.0645,32.7792"  # west,south,east,north
URL = "https://api.openstreetmap.org/api/0.6/map.json?bbox=" + BBOX

WALK_TYPES = {"footway", "pedestrian", "path", "steps", "living_street", "service", "residential",
              "unclassified", "track", "cycleway"}
DOOR_WAY_TYPES = {"footway", "pedestrian", "path", "steps", "corridor", "living_street", "cycleway"}


def meters(a_lat, a_lng, b_lat, b_lng):
    p1, p2 = math.radians(a_lat), math.radians(b_lat)
    dp, dl = p2 - p1, math.radians(b_lng - a_lng)
    h = math.sin(dp / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 2 * 6371000 * math.asin(math.sqrt(min(1.0, h)))


def seg_dist(p, a, b):
    kx, ky = 111320 * math.cos(math.radians(p[0])), 110540
    ax, ay = (a[1] - p[1]) * kx, (a[0] - p[0]) * ky
    bx, by = (b[1] - p[1]) * kx, (b[0] - p[0]) * ky
    dx, dy = bx - ax, by - ay
    t = max(0.0, min(1.0, -(ax * dx + ay * dy) / ((dx * dx + dy * dy) or 1)))
    return math.hypot(ax + t * dx, ay + t * dy)


def in_ring(lat, lng, ring):
    inside, j = False, len(ring) - 1
    for i in range(len(ring)):
        (yi, xi), (yj, xj) = ring[i], ring[j]
        if (yi > lat) != (yj > lat) and lng < (xj - xi) * (lat - yi) / (yj - yi) + xi:
            inside = not inside
        j = i
    return inside


def main():
    if len(sys.argv) > 1:
        data = json.load(open(sys.argv[1], encoding="utf-8"))
    else:
        req = urllib.request.Request(URL, headers={"User-Agent": "sdsu-wayfinder-cs210 (student project)"})
        data = json.load(urllib.request.urlopen(req, timeout=120))
    els = data["elements"]
    N = {e["id"]: e for e in els if e["type"] == "node"}
    W = {e["id"]: e for e in els if e["type"] == "way"}
    pt = lambda nid: (N[nid]["lat"], N[nid]["lon"])

    # ------------------------------------------------------------ walkways
    walkways = []
    for w in W.values():
        t = w.get("tags", {})
        if t.get("highway") not in WALK_TYPES or t.get("access") in ("private", "no") or t.get("foot") == "no" \
                or t.get("indoor") == "yes":
            continue
        ids = [i for i in w["nodes"] if i in N]
        if len(ids) < 2:
            continue
        level = (t.get("layer", "0") != "0") or t.get("bridge") == "yes" or t.get("tunnel") == "yes" \
            or t.get("covered") == "yes"
        walkways.append({"way": w["id"], "highway": t["highway"], "not_ground_level": bool(level),
                         "wheelchair": t.get("wheelchair", ""), "name": t.get("name", ""),
                         "nodes": [[i, round(N[i]["lat"], 7), round(N[i]["lon"], 7)] for i in ids]})

    # ------------------------------------------------------------ doors
    graph = json.load(open(GRAPH, encoding="utf-8"))
    buildings = [n for n in graph["nodes"] if n["type"] == "building"]
    known = [n for n in graph["nodes"] if n["type"] in ("entrance", "entrance_anchor") and n.get("lat") is not None
             and not n["id"].startswith("osm_")]
    outlines = []
    for w in W.values():
        t = w.get("tags", {})
        if t.get("building") and len(w["nodes"]) > 3:
            outlines.append((t.get("name", ""), "w%d" % w["id"], [[x for x in w["nodes"] if x in N]]))
    for r in (e for e in els if e["type"] == "relation" and e.get("tags", {}).get("building")):
        rings = [[x for x in W[m["ref"]]["nodes"] if x in N] for m in r["members"]
                 if m["type"] == "way" and m["role"] == "outer" and m["ref"] in W]
        if rings:
            outlines.append((r["tags"].get("name", ""), "r%d" % r["id"], rings))
    door_ways = [w for w in W.values() if w.get("tags", {}).get("highway") in DOOR_WAY_TYPES
                 and w["tags"].get("layer", "") not in ("-1", "-2") and w["tags"].get("tunnel") != "yes"
                 and w["tags"].get("indoor") != "yes"]
    out = []
    for b in buildings:
        best, best_d = None, 1e9
        for o in outlines:
            for ring in o[2]:
                coords = [pt(i) for i in ring]
                if in_ring(b["lat"], b["lng"], coords):
                    best, best_d = o, 0.0
                    break
                for a, c in zip(coords, coords[1:]):
                    d = seg_dist((b["lat"], b["lng"]), a, c)
                    if d < best_d:
                        best, best_d = o, d
            if best_d == 0.0:
                break
        if best is None or best_d > 25:
            continue
        ring_ids = {i for ring in best[2] for i in ring}
        segs = [(pt(a), pt(c)) for ring in best[2] for a, c in zip(ring, ring[1:])]
        wall = lambda p: min(seg_dist(p, a, c) for a, c in segs)
        cands = []
        for n in N.values():
            t = n.get("tags", {})
            if t.get("entrance") and t["entrance"] not in ("emergency", "exit", "service", "garage") \
                    and t.get("access") not in ("private", "no") and (n["id"] in ring_ids or wall(pt(n["id"])) < 3):
                cands.append({"lat": n["lat"], "lon": n["lon"], "src": "E", "steps": False, "wc": t.get("wheelchair", "")})
        for w in door_ways:
            ids = [i for i in w["nodes"] if i in N]
            for k, i in enumerate(ids):
                end = k in (0, len(ids) - 1)
                if i in ring_ids or (end and wall(pt(i)) < 3):
                    cands.append({"lat": N[i]["lat"], "lon": N[i]["lon"], "src": "P",
                                  "steps": w["tags"]["highway"] == "steps", "wc": ""})
        merged = []
        for c in cands:
            m0 = next((x for x in merged if meters(x["lat"], x["lon"], c["lat"], c["lon"]) < 8), None)
            if m0:
                m0["steps"] = m0["steps"] and c["steps"]
                if c["src"] == "E":
                    m0.update(src="E", lat=c["lat"], lon=c["lon"], wc=c["wc"])
            else:
                merged.append(dict(c))
        mine = [k for k in known if k.get("parent_building") == b["id"]]
        fresh = [c for c in merged if not any(meters(k["lat"], k["lng"], c["lat"], c["lon"]) < 10 for k in mine)]
        if fresh:
            code = b["id"].split("_")[1]
            out.append([code, best[1], best[0], [[round(c["lat"], 7), round(c["lon"], 7),
                                                   c["src"] + ("S" if c["steps"] else "") + (":" + c["wc"] if c["wc"] else "")]
                                                  for c in fresh]])
    result = {
        "source": "OpenStreetMap API 0.6 map call, bbox " + BBOX,
        "license": "Map data (c) OpenStreetMap contributors, Open Database License (ODbL): https://www.openstreetmap.org/copyright",
        "downloaded": data.get("timestamp") or "see git history",
        "doors_method": __doc__.split("Doors:")[1].strip(),
        "doors": out,
        "walkways": walkways,
    }
    with open(OUT, "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, separators=(",", ":"))
    print(f"{len(walkways)} walkways ({sum(len(w['nodes']) for w in walkways)} points), "
          f"{sum(len(b[3]) for b in out)} doors for {len(out)} buildings -> {OUT}")


if __name__ == "__main__":
    main()
