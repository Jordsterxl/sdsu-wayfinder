// Frontend logic tests. Runs in plain Node (v18+), no browser or server needed:
//     node tests/test_frontend.js
//
// Uses the route snapshot in frontend/js/demo-data.js (produced by the backend
// through the C++ server) and checks that the frontend turns every route into
// correct directions, and that building floor diagrams match the data.
'use strict';
const fs = require('fs');
const path = require('path');
const assert = require('assert');

const JS = path.join(__dirname, '..', 'frontend', 'js');
global.window = global;
for (const f of ['config.js', 'demo-data.js', 'directions.js', 'building.js']) {
  eval(fs.readFileSync(path.join(JS, f), 'utf8')); // eslint-disable-line no-eval
}
const D = window.Directions;
const BV = window.BuildingView;
const S = window.DEMO_DATA;

let passed = 0; let failed = 0;
function test(name, fn) {
  try { fn(); passed++; console.log(`ok   ${name}`); } catch (e) { failed++; console.log(`FAIL ${name}\n     ${e.message}`); }
}

// Expand the compact snapshot back into /api/route responses (same as api.js).
const places = S.places.places;
const buildings = new Map(places.filter((p) => p.type === 'building').map((b) => [b.id, b]));
const byBuilding = new Map();
places.forEach((p) => { if (p.parent_building) { if (!byBuilding.has(p.parent_building)) byBuilding.set(p.parent_building, []); byBuilding.get(p.parent_building).push(p); } });
const node = (i) => { const [id, label, type, floor, lat, lng, parent, extra] = S.nodes[i]; return { id, label, type, floor, lat, lng, parent_building: parent, ...(extra || {}) }; };
const routes = Object.entries(S.routes).map(([key, [idx, hops, seconds]]) => {
  const [goal, acc] = key.split('|');
  const nodes = idx.map(node);
  return { key, goal, accessible: acc === '1', estimated_seconds: seconds, seconds, nodes, path: nodes.map((n) => n.id),
    hops: hops.map(([k, s, a, fd]) => ({ kind: S.kinds[k], seconds: s, accessible: a, ...(fd != null ? { floor_delta: fd } : {}) })) };
});

test(`snapshot has routes in both modes (${routes.length} routes)`, () => {
  assert.ok(routes.some((r) => r.accessible) && routes.some((r) => !r.accessible));
});

test('step times add up to the backend total for every route', () => {
  for (const r of routes) {
    const sum = D.buildSteps(r, buildings).filter((s) => !s.extra).reduce((a, s) => a + s.seconds, 0);
    assert.ok(Math.abs(sum - r.estimated_seconds) < 0.15, `${r.key}: steps ${sum.toFixed(2)} vs ${r.estimated_seconds}`);
  }
});

test('every route starts with "Start", ends with "Arrive at <goal>"', () => {
  for (const r of routes) {
    const steps = D.buildSteps(r, buildings);
    assert.ok(/^Start at /.test(steps[0].text), `${r.key}: ${steps[0].text}`);
    const last = steps[steps.length - 1];
    assert.ok(/^Arrive at /.test(last.text), `${r.key}: ${last.text}`);
    const goal = r.nodes[r.nodes.length - 1];
    assert.ok(last.text.includes(D.placeLabel(goal, buildings)), `${r.key}: "${last.text}" vs ${D.placeLabel(goal, buildings)}`);
  }
});

test('directions never contain undefined/NaN and step nodes are valid', () => {
  for (const r of routes) {
    for (const s of D.buildSteps(r, buildings)) {
      assert.ok(!/undefined|NaN|null/.test(`${s.text} ${s.detail || ''}`), `${r.key}: ${s.text}`);
      s.nodes.forEach((i) => assert.ok(i >= 0 && i < r.nodes.length, `${r.key}: bad node index ${i}`));
    }
  }
});

test('up/down wording matches the floors', () => {
  for (const r of routes) {
    for (const s of D.buildSteps(r, buildings)) {
      const m = /(up|down) to (?:floor (-?\d+)|basement)/.exec(s.text);
      if (!m) continue;
      const from = Number(r.nodes[s.nodes[0]].floor);
      const to = m[2] !== undefined ? Number(m[2]) : -1;
      assert.strictEqual(m[1] === 'up', to > from, `${r.key}: ${s.text} (from ${from})`);
    }
  }
});

test('step-free routes never mention stairs or steps', () => {
  for (const r of routes.filter((x) => x.accessible)) {
    for (const s of D.buildSteps(r, buildings)) {
      assert.ok(!/stairs|steps/i.test(`${s.text} ${s.detail}`), `${r.key}: ${s.text} ${s.detail}`);
    }
  }
});

test('GMCS directions say you enter between floors 2 and 3', () => {
  const r = routes.find((x) => x.goal === 'room_gmcs314' && !x.accessible);
  const enter = D.buildSteps(r, buildings).find((s) => s.icon === 'enter');
  assert.ok(enter && /between floors 2 and 3/i.test(enter.detail), enter && enter.detail);
});

test('floor names', () => {
  assert.strictEqual(D.floorName(3), 'floor 3');
  assert.strictEqual(D.floorName(2.5), 'between floors 2 and 3');
  assert.strictEqual(D.floorName(-1), 'basement');
  assert.strictEqual(D.prettyRoom('GMCS314'), 'GMCS 314');
});

test('GMCS floor diagram: basement to floor 6, ground level at 2.5', () => {
  const info = BV.describe('building_053_geology_math_and_computer_science_gmcs', byBuilding);
  assert.deepStrictEqual(info.rows, [6, 5, 4, 3, 2, 1, -1]);
  assert.ok(info.entryLevels.includes(2.5), `entry levels ${info.entryLevels}`);
  assert.ok(info.rooms.length >= 40);
});

test('Library floor diagram: entrance on floor 2, basement exists', () => {
  const info = BV.describe('building_034_university_library', byBuilding);
  assert.ok(info.entryLevels.includes(2));
  assert.ok(info.rows.includes(-1));
});

console.log(`\n${passed} passed, ${failed} failed`);
process.exit(failed ? 1 : 0);
