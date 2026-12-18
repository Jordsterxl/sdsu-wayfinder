// ---------------------------------------------------------------------------
// Turns a route from the backend into readable directions.
//
// Input: the /api/route response: route.nodes[i] (type, floor, lat, lng, label,
// parent_building) and route.hops[i] (edge kind + seconds between node i and i+1).
// Nothing here searches for paths: it only describes the path it was given.
//
// Output: steps = [{ text, detail, seconds, zone, building, nodes:[i..j], icon, extra? }]
//   - every hop's seconds belong to exactly one step, so step seconds add up to
//     the backend's estimated_seconds ("extra" steps such as walking from your GPS
//     point to the nearest path are added on top and flagged)
// ---------------------------------------------------------------------------
(function (global) {
  'use strict';

  const OUTDOOR = new Set(['outdoor_path', 'stairs']);
  const R = 6371000;
  const rad = (d) => (d * Math.PI) / 180;

  function meters(a, b) {
    const dLat = rad(b.lat - a.lat); const dLng = rad(b.lng - a.lng);
    const h = Math.sin(dLat / 2) ** 2 + Math.cos(rad(a.lat)) * Math.cos(rad(b.lat)) * Math.sin(dLng / 2) ** 2;
    return 2 * R * Math.asin(Math.sqrt(h));
  }
  function bearing(a, b) {
    const y = Math.sin(rad(b.lng - a.lng)) * Math.cos(rad(b.lat));
    const x = Math.cos(rad(a.lat)) * Math.sin(rad(b.lat)) - Math.sin(rad(a.lat)) * Math.cos(rad(b.lat)) * Math.cos(rad(b.lng - a.lng));
    return ((Math.atan2(y, x) * 180) / Math.PI + 360) % 360;
  }
  const COMPASS = ['north', 'northeast', 'east', 'southeast', 'south', 'southwest', 'west', 'northwest'];
  const compass = (deg) => COMPASS[Math.round(deg / 45) % 8];
  const turnDelta = (from, to) => ((to - from + 540) % 360) - 180; // -180..180, + = right

  // ---------------------------------------------------------------- labels
  function buildingCode(label) {
    const m = /\(([A-Z][A-Z0-9/&-]{0,9})\)\s*$/.exec(label || '');
    return m ? m[1] : null;
  }
  function buildingShort(b) {
    if (!b) return 'the building';
    return buildingCode(b.label) || b.label;
  }
  function floorName(f) {
    if (f === null || f === undefined || Number.isNaN(Number(f))) return '';
    const n = Number(f);
    if (n === 0) return 'outside level';
    if (n === -1) return 'basement';
    if (n < -1) return `basement level ${-n}`;
    if (!Number.isInteger(n)) return `between floors ${Math.floor(n)} and ${Math.ceil(n)}`;
    return `floor ${n}`;
  }
  function prettyRoom(label) {
    const m = /^([A-Z]+)[ -]?(\d.*)$/i.exec(label || '');
    return m ? `${m[1].toUpperCase()} ${m[2]}` : label;
  }
  /** Human label for any place node. `buildings` = Map(id -> building node). */
  function placeLabel(n, buildings) {
    if (!n) return '';
    const b = buildings && buildings.get(n.parent_building);
    switch (n.type) {
      case 'room': return prettyRoom(n.label);
      case 'building': return n.label;
      case 'restroom': {
        if (/restroom map point/i.test(n.label)) return `Restroom at ${b ? b.label : n.label.replace(/ restroom map point.*/i, '')}`;
        return n.label.replace(/\s*\((?:user-confirmed|reported)[^)]*\)/i, '').replace(/^GMCS bathroom/i, 'GMCS restroom')
          + (Number(n.floor) ? `, ${floorName(n.floor)}` : '');
      }
      case 'entrance': {
        const m = /^(.*) mapped access \d+$/i.exec(n.label);
        if (m) return `${buildingCode(m[1]) || m[1]} entrance`;
        // Doors added from OpenStreetMap: "<building> south door (OpenStreetMap)"
        const o = /^(.*) ((?:north|south)?(?:east|west)?) door( \d+)? \(OpenStreetMap\)$/i.exec(n.label);
        if (o && o[2]) return `${buildingCode(o[1]) || o[1]} ${o[2]} door${o[3] || ''}`;
        return n.label.replace(/\s*\(.*\)\s*$/, '');
      }
      case 'entrance_anchor': return `${n.label.replace(/ inferred map anchor$/i, '')}`;
      case 'building_level': return n.label.replace(/\s*\(.*\)\s*$/, '');
      default: return n.label;
    }
  }

  // ---------------------------------------------------------------- zones
  // A "zone" is either outdoors or a building. Building-side nodes (entrances,
  // rooms, restrooms, levels) belong to their parent building.
  function zoneOf(n) {
    if (OUTDOOR.has(n.type)) return 'outdoor';
    if (n.type === 'building') return `b:${n.id}`;
    return n.parent_building ? `b:${n.parent_building}` : `n:${n.id}`;
  }

  // ---------------------------------------------------------------- outdoor turn-by-turn
  /** Split an outdoor stretch (node indexes) into "head/turn" legs at real turns. */
  function outdoorLegs(nodes, idx) {
    const legs = []; // {from, to, meters, bearing}
    for (let k = 0; k < idx.length - 1; k++) {
      const a = nodes[idx[k]]; const b = nodes[idx[k + 1]];
      const m = meters(a, b);
      legs.push({ from: idx[k], to: idx[k + 1], meters: m, bearing: m > 0.5 ? bearing(a, b) : null });
    }
    const stretches = [];
    let cur = null;
    for (let k = 0; k < legs.length; k++) {
      const leg = legs[k];
      if (!cur) { cur = { start: leg.from, end: leg.to, meters: leg.meters, heading: leg.bearing, turn: 0 }; continue; }
      if (cur.heading === null) cur.heading = leg.bearing;
      // Look ahead ~12 m so tiny zig-zags in the mapped path don't become "turns".
      let ahead = 0; let aheadBearing = null;
      for (let j = k; j < legs.length && ahead < 12; j++) {
        if (aheadBearing === null && legs[j].bearing !== null) aheadBearing = legs[j].bearing;
        ahead += legs[j].meters;
      }
      const delta = cur.heading === null || aheadBearing === null ? 0 : turnDelta(cur.heading, aheadBearing);
      if (Math.abs(delta) >= 40 && ahead >= 10 && cur.meters >= 8) {
        stretches.push(cur);
        cur = { start: leg.from, end: leg.to, meters: leg.meters, heading: aheadBearing, turn: delta };
      } else {
        cur.end = leg.to; cur.meters += leg.meters;
        if (cur.meters < 15 && leg.bearing !== null) cur.heading = leg.bearing; // settle the heading early on
      }
    }
    if (cur) stretches.push(cur);
    // Fold stretches shorter than ~15 m into a neighbour (keep the longer one's heading).
    for (let k = 0; k < stretches.length && stretches.length > 1;) {
      const st = stretches[k];
      if (st.meters >= 15) { k++; continue; }
      if (k > 0) {
        const prev = stretches[k - 1];
        prev.end = st.end; prev.meters += st.meters;
      } else {
        const next = stretches[1];
        next.start = st.start; next.meters += st.meters;
        if (st.meters > next.meters) next.heading = st.heading;
        next.turn = 0;
      }
      stretches.splice(k, 1);
      if (k > 0 && k < stretches.length) {
        // recompute the turn into the stretch that now follows the merged one
        const prev = stretches[k - 1]; const nxt = stretches[k];
        nxt.turn = prev.heading === null || nxt.heading === null ? 0 : turnDelta(prev.heading, nxt.heading);
      }
    }
    // A "turn" under 40° after merging is just continuing on.
    for (let k = 1; k < stretches.length; k++) {
      if (Math.abs(stretches[k].turn) < 40) {
        stretches[k - 1].end = stretches[k].end; stretches[k - 1].meters += stretches[k].meters;
        stretches.splice(k, 1); k--;
      }
    }
    return stretches;
  }
  function turnWords(delta) {
    const a = Math.abs(delta); const side = delta > 0 ? 'right' : 'left';
    if (a >= 150) return 'Make a U-turn';
    if (a >= 110) return `Turn sharply ${side}`;
    if (a >= 60) return `Turn ${side}`;
    return `Bear ${side}`;
  }

  // ---------------------------------------------------------------- vertical moves inside
  function verticalText(hop, fromFloor, toFloor, target) {
    const kind = (hop && hop.kind) || '';
    const how = /elevator/.test(kind) ? 'elevator' : /stairs/.test(kind) ? 'stairs' : null;
    const f0 = Number(fromFloor); const f1 = Number(toFloor);
    if (!Number.isFinite(f0) || !Number.isFinite(f1) || f0 === f1 || !how) {
      const name = /^Restroom at /.test(target) ? 'the restroom' : /entrance$/.test(target) ? `the ${target}` : target;
      return { icon: 'walk', text: `Walk to ${name}${Number.isFinite(f1) && f1 && !/restroom/.test(name) ? ` (${floorName(f1)})` : ''}` };
    }
    const dir = f1 > f0 ? 'up' : 'down';
    return {
      icon: how === 'elevator' ? 'elevator' : dir,
      text: `Take the ${how} ${dir} to ${floorName(f1)}`,
    };
  }

  function startDetail(n) {
    if (n.type === 'room' || n.type === 'restroom' || n.type === 'building_level') {
      const f = floorName(n.floor); return f ? f.charAt(0).toUpperCase() + f.slice(1) : '';
    }
    return '';
  }

  // ---------------------------------------------------------------- main
  /**
   * @param route  /api/route response (needs .nodes, .hops, optional .snap)
   * @param buildings Map(id -> building place)  (for names)
   * @param opts { units: 'imperial'|'metric' }
   */
  function buildSteps(route, buildings, opts = {}) {
    const nodes = route.nodes; const hops = route.hops || [];
    const steps = [];
    if (!nodes || !nodes.length) return steps;
    const B = (id) => (buildings && buildings.get(id)) || null;
    const fmtM = (m) => fmtDistance(m, opts.units);

    // 0) walking from the GPS / clicked point to the first path node (not in the backend total)
    const snap = route.snap && route.snap.from;
    if (snap && snap.meters > 0.5) {
      steps.push({ extra: true, icon: 'start', zone: 'outdoor', nodes: [0], seconds: Number(snap.seconds) || 0,
        text: `Walk to the nearest path (${fmtM(snap.meters)})`, detail: 'From your starting point' });
    }

    // 1) cut the path into runs of the same zone
    const runs = [];
    for (let i = 0; i < nodes.length; i++) {
      const z = zoneOf(nodes[i]);
      if (runs.length && runs[runs.length - 1].zone === z) runs[runs.length - 1].idx.push(i);
      else runs.push({ zone: z, idx: [i] });
    }
    // hop i (node i -> i+1) belongs to the run that contains node i+1
    const hopRun = new Array(hops.length);
    runs.forEach((r, ri) => r.idx.forEach((i) => { if (i > 0) hopRun[i - 1] = ri; }));
    const runSeconds = (ri) => hops.reduce((s, h, i) => s + (hopRun[i] === ri ? Number(h.seconds) || 0 : 0), 0);
    const first = nodes[0]; const last = nodes[nodes.length - 1];

    runs.forEach((run, ri) => {
      const isFirst = ri === 0; const isLast = ri === runs.length - 1;
      const secs = runSeconds(ri);

      if (run.zone === 'outdoor') {
        // include the node we came from so the first leg has a direction
        const idx = ri > 0 ? [runs[ri - 1].idx[runs[ri - 1].idx.length - 1], ...run.idx] : run.idx;
        const stretches = outdoorLegs(nodes, idx);
        const total = stretches.reduce((s, x) => s + x.meters, 0) || 1;
        const hasSteps = idx.some((i) => nodes[i].type === 'stairs')
          || hops.some((h, i) => hopRun[i] === ri && /stairs|nonaccessible/.test(h.kind || ''));
        stretches.forEach((st, k) => {
          const share = secs * (st.meters / total);
          const from = idx.indexOf(st.start); const to = idx.indexOf(st.end);
          const span = idx.slice(from, to + 1);
          const stairsHere = span.some((i) => nodes[i].type === 'stairs');
          const afterBuilding = k === 0 && steps.length > 0 && steps[steps.length - 1].icon === 'through';
          const text = k === 0
            ? `${afterBuilding ? 'Continue' : 'Head'} ${compass(st.heading ?? 0)} for ${fmtM(st.meters)}`
            : `${turnWords(st.turn)} and walk ${fmtM(st.meters)}`;
          steps.push({ zone: 'outdoor', icon: k === 0 ? 'walk' : (st.turn > 0 ? 'right' : 'left'), nodes: span, seconds: share,
            meters: st.meters, text, detail: stairsHere ? 'Includes outdoor steps' : '' });
        });
        if (hasSteps && !stretches.some((s) => s.meters)) steps[steps.length - 1].detail = 'Includes outdoor steps';
        return;
      }

      // ---- building run
      const bId = run.zone.startsWith('b:') ? run.zone.slice(2) : null;
      const bld = B(bId) || (nodes[run.idx[0]].type === 'building' ? nodes[run.idx[0]] : null);
      const bName = bld ? bld.label : placeLabel(nodes[run.idx[0]], buildings);
      const runHops = hops.map((h, i) => ({ h, i })).filter((x) => hopRun[x.i] === ri);

      if (isFirst && isLast) {
        // whole trip inside one building (e.g. room -> room)
        steps.push({ zone: run.zone, building: bId, icon: 'start', nodes: [run.idx[0]], seconds: 0,
          text: `Start at ${placeLabel(first, buildings)}`, detail: startDetail(first) });
        addInside(run, runHops, bId);
        return;
      }
      if (isFirst) {
        // leaving the building we start in
        const exitNode = nodes[run.idx[run.idx.length - 1]];
        steps.push({ zone: run.zone, building: bId, icon: 'start', nodes: [run.idx[0]], seconds: 0,
          text: `Start at ${placeLabel(first, buildings)}`, detail: startDetail(first) });
        if (run.idx.length > 1) {
          const h = runHops[runHops.length - 1]?.h;
          const how = /elevator/.test(h?.kind || '') ? 'elevator' : /stairs/.test(h?.kind || '') ? 'stairs' : null;
          const f0 = Number(first.floor); const f1 = Number(exitNode.floor);
          const exitName = placeLabel(exitNode, buildings);
          const where = Number.isFinite(f1) && f1 ? ` (${floorName(f1)})` : '';
          const text = how && f0 !== f1
            ? `Take the ${how} ${f1 > f0 ? 'up' : 'down'} to the ${exitName}${where} and leave the building`
            : exitNode.type === 'entrance' ? `Leave by the ${exitName}` : `Leave ${bName}`;
          steps.push({ zone: run.zone, building: bId, icon: how === 'elevator' ? 'elevator' : how ? (f1 > f0 ? 'up' : 'down') : 'walk',
            nodes: run.idx, seconds: secs, text, detail: /estimate/.test(h?.kind || '') ? 'Indoor time is an estimate' : '' });
        }
        return;
      }
      if (!isLast) {
        // a shortcut through a building between two walkways
        steps.push({ zone: run.zone, building: bId, icon: 'through', nodes: [runs[ri - 1].idx.slice(-1)[0], ...run.idx], seconds: secs,
          text: `Go through ${bName}`, detail: 'Enter and leave by its doors' });
        return;
      }
      // last run: entering the destination building
      const entry = nodes[run.idx[0]];
      const entryHop = runHops.length ? runHops[0] : null;
      const enterSecs = entryHop ? Number(entryHop.h.seconds) || 0 : 0;
      const level = entry.type === 'entrance' || entry.type === 'entrance_anchor' ? floorName(entry.floor) : '';
      const isGround = entry.type === 'entrance' && /ground level|between floors/i.test(entry.label);
      if (last.type === 'building') {
        const door = run.idx.map((i) => nodes[i]).find((n) => n.type === 'entrance');
        const doorLevel = door ? floorName(door.floor) : '';
        steps.push({ zone: run.zone, building: bId, icon: 'arrive', nodes: [runs[ri - 1].idx.slice(-1)[0], ...run.idx], seconds: secs,
          text: `Arrive at ${bName}`,
          detail: door ? `Enter by the ${placeLabel(door, buildings)}${doorLevel && doorLevel !== 'floor 1' ? ` (${doorLevel})` : ''}` : '' });
        return;
      }
      steps.push({ zone: run.zone, building: bId, icon: 'enter', nodes: [runs[ri - 1].idx.slice(-1)[0], run.idx[0]], seconds: enterSecs,
        text: entry.type === 'entrance' ? `Enter ${bName} at the ${placeLabel(entry, buildings)}` : `Go into ${bName}`,
        detail: level ? `${level.charAt(0).toUpperCase() + level.slice(1)}${isGround ? ' (ground level)' : ''}` : '' });
      addInside({ idx: run.idx }, runHops.slice(1), bId);
    });

    // inside moves after entering (or for an all-indoor trip)
    function addInside(run, runHops, bId) {
      for (const { h, i } of runHops) {
        const a = nodes[i]; const b = nodes[i + 1];
        const kind = h.kind || '';
        const s = Number(h.seconds) || 0;
        if (b.type === 'building') {
          steps.push({ zone: `b:${bId}`, building: bId, icon: 'arrive', nodes: [i, i + 1], seconds: s, text: `Arrive at ${b.label}`, detail: '' });
          continue;
        }
        if (/alias|internal_connection|basement_internal/.test(kind) || (a.type === 'entrance' && b.type === 'entrance')) {
          steps.push({ zone: `b:${bId}`, building: bId, icon: 'walk', nodes: [i, i + 1], seconds: s,
            text: `Continue inside to the ${placeLabel(b, buildings)}`, detail: floorName(b.floor) });
          continue;
        }
        const v = verticalText(h, a.floor, b.floor, placeLabel(b, buildings));
        steps.push({ zone: `b:${bId}`, building: bId, icon: v.icon, nodes: [i, i + 1], seconds: s, text: v.text,
          detail: /estimate/.test(kind) ? 'Indoor time is an estimate' : '' });
      }
      const end = nodes[nodes.length - 1];
      if (end.type !== 'building') {
        const endName = placeLabel(end, buildings); const endFloor = Number(end.floor) ? floorName(end.floor) : '';
        steps.push({ zone: `b:${bId}`, building: bId, icon: 'arrive', nodes: [nodes.length - 1], seconds: 0,
          text: `Arrive at ${endName}`, detail: endFloor && !endName.includes(endFloor) ? endFloor.charAt(0).toUpperCase() + endFloor.slice(1) : '' });
      }
    }

    // A route that ends outdoors (shouldn't happen with place goals) still gets an arrive line.
    if (!steps.length || steps[steps.length - 1].icon !== 'arrive') {
      steps.push({ zone: zoneOf(last), icon: 'arrive', nodes: [nodes.length - 1], seconds: 0, text: `Arrive at ${placeLabel(last, buildings)}`, detail: '' });
    }
    return steps;
  }

  function fmtDistance(m, units) {
    if (units === 'metric') return m < 1000 ? `${Math.max(1, Math.round(m / 5) * 5 || Math.round(m))} m` : `${(m / 1000).toFixed(1)} km`;
    const ft = m * 3.28084;
    if (ft < 1000) return `${Math.max(10, Math.round(ft / 10) * 10)} ft`;
    return `${(m / 1609.344).toFixed(ft < 52800 ? 1 : 0)} mi`;
  }

  /** Totals for the summary card. */
  function routeFacts(route) {
    const nodes = route.nodes || []; const hops = route.hops || [];
    let outdoorM = 0;
    for (let i = 0; i < nodes.length - 1; i++) {
      if (OUTDOOR.has(nodes[i].type) || OUTDOOR.has(nodes[i + 1].type)) outdoorM += meters(nodes[i], nodes[i + 1]);
    }
    const kinds = hops.map((h) => h.kind || '');
    return {
      outdoorMeters: outdoorM + ((route.snap && route.snap.from && route.snap.from.meters) || 0),
      usesStairs: kinds.some((k) => /stairs(?!_estimate_alt)/.test(k) && !/elevator/.test(k)) || kinds.some((k) => /nonaccessible/.test(k)),
      usesElevator: kinds.some((k) => /elevator/.test(k)),
      indoorEstimate: kinds.some((k) => /estimate/.test(k)),
      buildingsPassed: new Set(nodes.filter((n) => !OUTDOOR.has(n.type)).map((n) => n.parent_building || n.id)).size,
    };
  }

  global.Directions = { buildSteps, routeFacts, placeLabel, prettyRoom, floorName, buildingCode, buildingShort, fmtDistance, meters, zoneOf };
})(typeof window !== 'undefined' ? window : globalThis);
