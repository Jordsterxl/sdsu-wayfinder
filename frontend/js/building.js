// ---------------------------------------------------------------------------
// Building floor diagram, generated from the graph for any building.
//
// SDSU doesn't publish where rooms are inside each floor, so this shows what
// the data does know: which floors exist (basements included), which floor
// each room / restroom is on, and the level(s) you enter at (including
// split levels like GMCS's main entrance "between floors 2 and 3").
// When a route ends (or starts) in the building, its floors are highlighted.
// ---------------------------------------------------------------------------
(function (global) {
  'use strict';

  const D = global.Directions;
  const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const num = (f) => (f === null || f === undefined || f === '' ? NaN : Number(f));

  /** Group a building's places by floor. */
  function describe(buildingId, placesByBuilding) {
    const items = placesByBuilding.get(buildingId) || [];
    const rooms = items.filter((p) => p.type === 'room');
    const restrooms = items.filter((p) => p.type === 'restroom');
    const doors = items.filter((p) => p.type === 'entrance' || p.type === 'entrance_anchor');
    const levels = items.filter((p) => p.type === 'building_level');

    const placed = [...rooms, ...restrooms.filter((r) => num(r.floor) !== 0), ...levels];
    const floorNums = placed.map((p) => num(p.floor)).filter(Number.isFinite);
    const doorFloors = doors.map((d) => num(d.floor)).filter(Number.isFinite);
    const all = [...floorNums, ...doorFloors];
    const lo = Math.floor(Math.min(...all, 1)); const hi = Math.ceil(Math.max(...all, 1));
    const rows = [];
    for (let f = hi; f >= lo; f--) if (f !== 0) rows.push(f); // 0 = "outside level" in this data
    return {
      rooms, restrooms, doors, levels, rows,
      unknownFloor: restrooms.filter((r) => num(r.floor) === 0),
      entryLevels: [...new Set(doorFloors)].sort((a, b) => b - a),
      guessed: rooms.some((r) => /guess/i.test(r.floor_confidence || '')),
    };
  }

  function create(container, { onPlaceClick } = {}) {
    let current = null;

    container.addEventListener('click', (e) => {
      const chip = e.target.closest('[data-place]');
      if (chip && onPlaceClick) onPlaceClick(chip.dataset.place);
    });

    /**
     * @param building  building place
     * @param ctx { placesByBuilding, buildings(Map) }
     * @param hl  optional { goal, start, entry, exit, via, floors:[...] }  (ids / floor numbers)
     */
    function render(building, ctx, hl = {}) {
      current = building;
      if (!building) { container.innerHTML = '<p class="fine">Pick a building to see its floors.</p>'; return; }
      const info = describe(building.id, ctx.placesByBuilding);
      const label = (p) => D.placeLabel(p, ctx.buildings);
      const short = (p) => (p.type === 'room' ? D.prettyRoom(p.label).replace(/^[A-Z]+ /, '') : 'WC');
      const chip = (p) => {
        const cls = [p.type, hl.goal === p.id ? 'is-goal' : '', hl.start === p.id ? 'is-start' : ''].join(' ');
        const title = `${label(p)}${p.capacity ? ` · ${p.capacity} seats` : ''}${p.features ? ` · ${p.features}` : ''}`;
        return `<button class="chip-room ${cls}" data-place="${esc(p.id)}" title="${esc(title)}">${esc(short(p))}</button>`;
      };
      const onFloor = (list, f) => list.filter((p) => num(p.floor) === f)
        .sort((a, b) => a.label.localeCompare(b.label, undefined, { numeric: true }));

      const lit = new Set((hl.floors || []).map(Number));
      const doorAt = (f) => info.doors.filter((d) => num(d.floor) === f);
      const doorBand = (f) => {
        const ds = doorAt(f);
        if (!ds.length) return '';
        const isEntry = hl.entry != null && Number(hl.entry) === f; const isExit = hl.exit != null && Number(hl.exit) === f;
        const half = !Number.isInteger(f);
        // Entrances are where you walk in from outside; call it "ground level" when the
        // data says so (split levels like GMCS 2.5, or labels like "2nd floor at ground level").
        const ground = half || ds.some((d) => /ground level|between floors/i.test(d.label));
        const where = esc(D.floorName(f).replace(/^./, (c) => c.toUpperCase()));
        return `<div class="door-band${half ? ' half' : ''}${isEntry || isExit ? ' lit' : ''}">
          <span class="db-label">${ground ? 'Ground level' : 'Entrance level'} · ${where}</span>
          <span class="db-doors">${ds.length} entrance${ds.length > 1 ? 's' : ''}${isEntry ? ' · <b>you enter here</b>' : isExit ? ' · <b>you leave here</b>' : ''}</span>
        </div>`;
      };

      let html = '';
      info.rows.forEach((f, i) => {
        // An entrance on a whole floor gets a band right above that floor's row.
        if (doorAt(f).length) html += doorBand(f);
        const rooms = onFloor(info.rooms, f); const wcs = onFloor(info.restrooms, f); const lv = onFloor(info.levels, f);
        const isGoal = [...rooms, ...wcs, ...lv].some((p) => p.id === hl.goal);
        const isStart = [...rooms, ...wcs, ...lv].some((p) => p.id === hl.start);
        html += `<div class="floor${lit.has(f) ? ' lit' : ''}${isGoal ? ' goal' : ''}${isStart ? ' start' : ''}">
          <div class="floor-name"><span>${f < 0 ? (f === -1 ? 'Basement' : `B${-f}`) : `Floor ${f}`}${isGoal && hl.via ? `<small>${esc(hl.via)}</small>` : ''}</span></div>
          <div class="floor-body">
            ${rooms.map(chip).join('')}${wcs.map(chip).join('')}
            ${lv.map((p) => `<button class="chip-room level${hl.goal === p.id ? ' is-goal' : ''}" data-place="${esc(p.id)}" title="${esc(p.label)}">Lower-level access</button>`).join('')}
            ${!rooms.length && !wcs.length && !lv.length ? '<span class="floor-empty">No rooms listed</span>' : ''}
          </div>
        </div>`;
        // A split-level entrance (e.g. 2.5) sits between this row and the next one down.
        const next = info.rows[i + 1];
        info.entryLevels
          .filter((h) => !Number.isInteger(h) && h < f && h > (next === undefined ? f - 1 : next))
          .forEach((h) => { html += doorBand(h); });
      });

      const unknown = info.unknownFloor.length
        ? `<div class="floor unknown"><div class="floor-name">Floor unknown</div><div class="floor-body">${info.unknownFloor.map((p) => `<button class="chip-room restroom${hl.goal === p.id ? ' is-goal' : ''}" data-place="${esc(p.id)}" title="${esc(label(p))}: shown on the campus map, floor not listed">WC</button>`).join('')}</div></div>`
        : '';

      const notes = [
        'Rooms are grouped by floor. SDSU doesn’t publish where rooms sit on each floor, so positions within a floor aren’t shown.',
        info.guessed ? 'Most floors are inferred from room numbers (e.g. 314 → floor 3).' : '',
      ].filter(Boolean).join(' ');

      container.innerHTML = `<div class="floor-stack">${html}${unknown}</div><p class="fine bv-note">${esc(notes)}</p>`;
      return info;
    }

    return { render, get building() { return current; } };
  }

  global.BuildingView = { create, describe };
})(window);
