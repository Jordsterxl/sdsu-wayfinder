// ---------------------------------------------------------------------------
// SDSU Wayfinder: UI logic (map, search, route panel, step-by-step, location,
// building floors). All backend calls go through CampusAPI (api.js); route
// descriptions come from Directions (directions.js); floor diagrams from
// BuildingView (building.js).
// ---------------------------------------------------------------------------
(() => {
  'use strict';

  const CFG = window.APP_CONFIG;
  const API = window.CampusAPI;
  const D = window.Directions;
  const BV = window.BuildingView;
  const $ = (id) => document.getElementById(id);
  const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const isPhone = () => window.matchMedia('(max-width: 760px)').matches;
  const DEST_TYPES = new Set(['room', 'building', 'restroom', 'building_level']);

  // localStorage can be unavailable (private mode, sandboxed frames): never let it crash the app.
  const store = {
    get(k, d) { try { const v = localStorage.getItem(`sdsuWayfinder.${k}`); return v == null ? d : JSON.parse(v); } catch (_) { return d; } },
    set(k, v) { try { localStorage.setItem(`sdsuWayfinder.${k}`, JSON.stringify(v)); } catch (_) { /* ignore */ } },
  };

  const state = {
    meta: null,
    places: [], byId: new Map(), buildings: new Map(), placesByBuilding: new Map(),
    from: { kind: 'gps' },  // {kind:'gps'} | {kind:'point',lat,lng} | {kind:'node',id}
    to: null,               // node id
    user: null,             // {lat,lng,acc,test}
    route: null, steps: [], step: -1,
    units: store.get('units', CFG.DEFAULT_UNITS),
    accessible: store.get('accessible', false),
    view: 'map', reqId: 0, watchId: null, bvBuilding: null,
  };

  // ------------------------------------------------------------ formatting
  const walkSpeed = () => Number(state.meta?.assumptions?.walking_speed_mps) || 1.37;
  const fmtDist = (m) => D.fmtDistance(m, state.units);
  function fmtDur(s) {
    if (s < 60) return `${Math.max(1, Math.round(s))} sec`;
    const min = Math.round(s / 60);
    return min < 60 ? `${min} min` : `${Math.floor(min / 60)} hr ${min % 60} min`;
  }
  const fmtClock = (d) => d.toLocaleTimeString([], { hour: 'numeric', minute: '2-digit' });
  const label = (p) => D.placeLabel(p, state.buildings);
  const bShort = (b) => (b ? D.buildingCode(b.label) || b.label.replace(/^The /, '').split(/[ ,/&(]/).filter(Boolean).slice(0, 2).join(' ') : '');
  const capFirst = (s) => (s ? s.charAt(0).toUpperCase() + s.slice(1) : s);

  let toastTimer;
  function toast(msg, type = '', ms = 4000) {
    const t = $('toast');
    t.textContent = msg; t.className = `toast show ${type}`;
    clearTimeout(toastTimer); toastTimer = setTimeout(() => t.classList.remove('show'), ms);
  }

  // ------------------------------------------------------------ places
  function setPlaces(meta) {
    state.meta = meta;
    state.places = meta.places;
    state.byId = new Map(meta.places.map((p) => [p.id, p]));
    state.buildings = new Map(meta.places.filter((p) => p.type === 'building').map((b) => [b.id, b]));
    state.placesByBuilding = new Map();
    for (const p of meta.places) {
      if (!p.parent_building) continue;
      if (!state.placesByBuilding.has(p.parent_building)) state.placesByBuilding.set(p.parent_building, []);
      state.placesByBuilding.get(p.parent_building).push(p);
    }
    for (const b of state.buildings.values()) {
      const items = state.placesByBuilding.get(b.id) || [];
      b.roomCount = items.filter((p) => p.type === 'room').length;
      b.restroomCount = items.filter((p) => p.type === 'restroom').length;
    }
    drawBuildingMarkers();
    fillBuildingSelect();
    fillSchedulePlaces();
    renderHome();
  }

  // ------------------------------------------------------------ map
  let map; let baseLayer = 'streets';
  let userMarker; let accCircle; let pointMarker;
  const markers = new Map();
  const routeLayer = L.layerGroup();
  const stepLayer = L.layerGroup();
  const tiles = {
    streets: L.tileLayer('https://tile.openstreetmap.org/{z}/{x}/{y}.png', {
      maxZoom: 20, maxNativeZoom: 19, attribution: '&copy; <a href="https://www.openstreetmap.org/copyright">OpenStreetMap</a> contributors',
    }),
    satellite: L.tileLayer('https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}', {
      maxZoom: 20, maxNativeZoom: 19, attribution: 'Imagery &copy; Esri, Maxar, Earthstar Geographics',
    }),
  };

  function initMap() {
    map = L.map('map', { zoomControl: false, minZoom: 11, maxZoom: 20, zoomSnap: 0.5 })
      .setView(CFG.CAMPUS_CENTER, isPhone() ? CFG.DEFAULT_ZOOM - 0.5 : CFG.DEFAULT_ZOOM);
    tiles.streets.addTo(map);
    routeLayer.addTo(map); stepLayer.addTo(map);
    L.control.zoom({ position: 'bottomright' }).addTo(map);
    L.control.scale({ position: 'bottomleft' }).addTo(map);
    const onZoom = () => { map.getContainer().classList.toggle('zoom-far', map.getZoom() < 16); declutterLabels(); };
    map.on('zoomend', onZoom); map.on('moveend', declutterLabels);
    map.on('popupopen', (e) => {
      e.popup.getElement().addEventListener('click', (ev) => {
        const btn = ev.target.closest('[data-act]');
        if (!btn) return;
        const id = btn.dataset.id;
        map.closePopup();
        if (btn.dataset.act === 'to') setTo(id);
        if (btn.dataset.act === 'from') setFrom({ kind: 'node', id });
        if (btn.dataset.act === 'floors') showBuilding(id);
      });
    });
  }

  function drawBuildingMarkers() {
    markers.forEach((m) => m.remove()); markers.clear();
    for (const b of state.buildings.values()) {
      const text = bShort(b);
      const icon = L.divIcon({
        className: 'bm-wrap', iconSize: null,
        html: `<div class="bm${b.roomCount ? ' has-rooms' : ''}">${esc(text)}</div>`,
      });
      const m = L.marker([b.lat, b.lng], { icon, title: b.label, riseOnHover: true, zIndexOffset: b.roomCount ? 500 : 0 })
        .bindPopup(() => popupHtml(b), { autoPanPadding: [40, 80] })
        .addTo(map);
      markers.set(b.id, m);
    }
    declutterLabels();
  }

  function popupHtml(b) {
    const items = state.placesByBuilding.get(b.id) || [];
    const doors = items.filter((p) => p.type === 'entrance' || p.type === 'entrance_anchor');
    const levels = [...new Set(doors.map((d) => Number(d.floor)).filter(Number.isFinite))].sort((x, y) => x - y);
    const levelText = levels.length ? `Entrance level${levels.length > 1 ? 's' : ''}: ${levels.map(D.floorName).join(', ')}` : '';
    let dist = '';
    const u = userPoint();
    if (u) dist = `<b>${fmtDist(D.meters(u, b))}</b> from ${state.user?.test || state.from.kind === 'point' ? 'your start point' : 'you'} <span class="muted">(straight line)</span><br>`;
    const counts = [b.roomCount ? `${b.roomCount} listed room${b.roomCount > 1 ? 's' : ''}` : '', b.restroomCount ? `${b.restroomCount} restroom${b.restroomCount > 1 ? 's' : ''}` : ''].filter(Boolean).join(' · ');
    return `<div class="pop-code">${esc(D.buildingCode(b.label) || '')}</div><div class="pop-name">${esc(b.label)}</div>
      <div class="pop-meta">${dist}${counts ? `${esc(counts)}<br>` : ''}${esc(capFirst(levelText))}</div>
      <div class="pop-actions">
        <button class="btn primary" data-act="to" data-id="${esc(b.id)}">Directions</button>
        ${b.roomCount || b.restroomCount ? `<button class="btn" data-act="floors" data-id="${esc(b.id)}">Floors</button>` : ''}
        <button class="btn" data-act="from" data-id="${esc(b.id)}">Start here</button>
      </div>`;
  }

  // Some labels sit 15-30 m apart; when two would overlap, the less important one becomes a dot.
  function declutterLabels() {
    if (!map) return;
    const ranked = [...state.buildings.values()].map((b) => ({ b, el: markers.get(b.id)?.getElement()?.querySelector('.bm') }))
      .filter((x) => x.el)
      .sort((x, y) => score(y) - score(x));
    function score({ b, el }) { return (el.classList.contains('selected') ? 1000 : 0) + (b.roomCount || 0) * 2 + (b.restroomCount ? 1 : 0); }
    const placed = [];
    for (const { b, el } of ranked) {
      const p = map.latLngToContainerPoint([b.lat, b.lng]);
      const w = el.textContent.length * 7.2 + 16; const h = 20;
      const box = { x0: p.x - w / 2, x1: p.x + w / 2, y0: p.y - h / 2, y1: p.y + h / 2 };
      const hit = placed.some((q) => box.x0 < q.x1 && box.x1 > q.x0 && box.y0 < q.y1 && box.y1 > q.y0);
      el.classList.toggle('collapsed', hit);
      if (!hit) placed.push(box);
    }
  }

  function selectMarker(id) {
    markers.forEach((m, k) => m.getElement()?.querySelector('.bm')?.classList.toggle('selected', k === id));
    declutterLabels();
  }

  function toggleLayer() {
    map.removeLayer(tiles[baseLayer]);
    baseLayer = baseLayer === 'streets' ? 'satellite' : 'streets';
    tiles[baseLayer].addTo(map);
    $('layerBtn').classList.toggle('active', baseLayer === 'satellite');
  }

  // ------------------------------------------------------------ route drawing
  function drawRoute(r) {
    routeLayer.clearLayers(); stepLayer.clearLayers();
    const pts = r.nodes.map((n) => [n.lat, n.lng]);
    const snap = r.snap && r.snap.from;
    if (snap) pts.unshift([snap.lat, snap.lng]);
    // Outdoor parts solid, inside-building parts dashed.
    const segs = []; let cur = null;
    const offset = snap ? 1 : 0;
    for (let i = 0; i < pts.length - 1; i++) {
      const a = r.nodes[Math.max(0, i - offset)]; const b = r.nodes[i + 1 - offset];
      const indoor = i >= offset && D.zoneOf(a) !== 'outdoor' && D.zoneOf(b) !== 'outdoor';
      if (!cur || cur.indoor !== indoor) { cur = { indoor, pts: [pts[i]] }; segs.push(cur); }
      cur.pts.push(pts[i + 1]);
    }
    for (const s of segs) {
      L.polyline(s.pts, { color: '#fff', weight: 10, opacity: 0.95, lineJoin: 'round', interactive: false }).addTo(routeLayer);
      L.polyline(s.pts, { color: '#1a73e8', weight: 6, opacity: 1, lineJoin: 'round', dashArray: s.indoor ? '2 10' : null, lineCap: 'round', interactive: false }).addTo(routeLayer);
    }
    // outdoor steps on the route (only appear when step-free is off)
    r.nodes.filter((n) => n.type === 'stairs').forEach((n) => {
      L.marker([n.lat, n.lng], { interactive: false, icon: L.divIcon({ className: '', iconSize: null, html: '<div class="stairs-dot" title="Steps"></div>' }) }).addTo(routeLayer);
    });
    const start = pts[0]; const end = pts[pts.length - 1];
    L.marker(start, { interactive: false, icon: L.divIcon({ className: '', iconSize: null, html: '<div class="pin start"></div>' }) }).addTo(routeLayer);
    L.marker(end, { interactive: false, zIndexOffset: 1000, icon: L.divIcon({ className: '', iconSize: null, html: '<div class="pin end"></div>' }) }).addTo(routeLayer);
  }

  function fitRoute() {
    const r = state.route; if (!r) return;
    const pts = r.nodes.map((n) => [n.lat, n.lng]);
    if (r.snap?.from) pts.push([r.snap.from.lat, r.snap.from.lng]);
    const pad = isPhone() ? [40, 40] : [70, 70];
    map.fitBounds(L.latLngBounds(pts), { paddingTopLeft: pad, paddingBottomRight: isPhone() ? [40, 260] : pad, maxZoom: 18.5 });
  }

  // ------------------------------------------------------------ location
  let flyOnFix = false; let fixWaiters = [];

  function drawUser() {
    const u = state.user;
    if (!u) { userMarker?.remove(); accCircle?.remove(); userMarker = accCircle = null; return; }
    const icon = L.divIcon({ className: '', iconSize: null, html: '<div class="user-dot"></div>' });
    if (!userMarker) {
      userMarker = L.marker([u.lat, u.lng], { icon, interactive: false, zIndexOffset: 2000, keyboard: false }).addTo(map);
      accCircle = L.circle([u.lat, u.lng], { radius: u.acc || 10, color: '#1a73e8', weight: 1, fillOpacity: 0.08, interactive: false }).addTo(map);
    } else {
      userMarker.setLatLng([u.lat, u.lng]).setIcon(icon);
      accCircle.setLatLng([u.lat, u.lng]).setRadius(u.acc || 10);
    }
  }

  function drawPoint() {
    pointMarker?.remove(); pointMarker = null;
    if (state.from.kind !== 'point') return;
    pointMarker = L.marker([state.from.lat, state.from.lng], { interactive: false, zIndexOffset: 1900,
      icon: L.divIcon({ className: '', iconSize: null, html: '<div class="user-dot test"></div>' }) }).addTo(map);
  }

  function startWatch() {
    if (!('geolocation' in navigator)) { toast('Your browser does not support location.', 'error'); return false; }
    if (state.watchId != null) return true;
    $('locateBtn').classList.add('busy');
    state.watchId = navigator.geolocation.watchPosition(onPosition, onPositionError, { enableHighAccuracy: true, maximumAge: 10000, timeout: 20000 });
    return true;
  }

  function onPosition(p) {
    $('locateBtn').classList.remove('busy');
    $('locateBtn').classList.add('active');
    // Optional fixed correction (config.js GPS_OFFSET_METERS) for a device whose
    // location reads consistently off in one direction.
    const off = CFG.GPS_OFFSET_METERS || {};
    const lat = p.coords.latitude + (Number(off.north) || 0) / 111320;
    const lng = p.coords.longitude + (Number(off.east) || 0) / (111320 * Math.cos(p.coords.latitude * Math.PI / 180));
    state.user = { lat, lng, acc: p.coords.accuracy };
    drawUser();
    fixWaiters.forEach((f) => f(state.user)); fixWaiters = [];
    if (flyOnFix) { flyOnFix = false; $('toast').classList.remove('show'); focusUser(); }
  }

  function onPositionError(err) {
    $('locateBtn').classList.remove('busy', 'active');
    const msg = {
      1: 'Location is blocked. Allow it in your browser, or click the map to choose a starting point.',
      2: "Couldn't find your location. Try again outside, or choose a starting point.",
      3: 'Finding your location timed out. Try again, or choose a starting point.',
    }[err.code] || 'Location error.';
    if (err.code === 1 || !state.user) { navigator.geolocation.clearWatch(state.watchId); state.watchId = null; }
    flyOnFix = false;
    fixWaiters.forEach((f) => f(null)); fixWaiters = [];
    toast(msg, 'error', 6000);
  }

  /** Resolve with the user's position (or null) within ~12 s. */
  function waitForFix() {
    if (state.user) return Promise.resolve(state.user);
    if (!startWatch()) return Promise.resolve(null);
    return new Promise((resolve) => {
      fixWaiters.push(resolve);
      setTimeout(() => resolve(state.user), 12000);
    });
  }

  function locate() {
    if (state.user) { focusUser(); return; }
    flyOnFix = true;
    if (startWatch()) toast('Finding your location…', '', 2500);
  }

  function focusUser() {
    setView('map');
    const u = state.user;
    const fromCampus = D.meters(u, { lat: CFG.CAMPUS_CENTER[0], lng: CFG.CAMPUS_CENTER[1] });
    if (fromCampus > CFG.OFF_CAMPUS_METERS) {
      toast(`You're about ${fmtDist(fromCampus)} from SDSU. Routes start at the nearest campus path.`, '', 5000);
      map.fitBounds(L.latLngBounds([[u.lat, u.lng], CFG.CAMPUS_CENTER]), { padding: [60, 60] });
    } else {
      map.flyTo([u.lat, u.lng], 18, { duration: 0.6 });
    }
  }

  function userPoint() {
    if (state.from.kind === 'point') return { lat: state.from.lat, lng: state.from.lng };
    if (state.from.kind === 'node') return placeFor(state.from.id);
    return state.user;
  }

  // ------------------------------------------------------------ pick a start point on the map
  function startPick() {
    setView('map');
    document.body.classList.add('picking');
    $('pickBanner').hidden = false;
    if (isPhone()) collapseSheet(true);
    map.off('click', onPick); map.on('click', onPick);
  }
  function onPick(e) {
    endPick();
    setFrom({ kind: 'point', lat: e.latlng.lat, lng: e.latlng.lng });
  }
  function endPick() {
    document.body.classList.remove('picking');
    $('pickBanner').hidden = true;
    map.off('click', onPick);
  }

  // ------------------------------------------------------------ search (shared combobox)
  const norm = (s) => String(s).toUpperCase().replace(/[^A-Z0-9]/g, '');
  const RESTROOM_Q = /^(rest|bath|toil|wc|loo|wash|lav|men|women)/i;

  function placeItem(p) {
    const b = state.buildings.get(p.parent_building);
    if (p.type === 'room') {
      const bits = [b ? bShort(b) : '', D.floorName(p.floor), p.capacity ? `${p.capacity} seats` : ''].filter(Boolean);
      return { kind: 'place', id: p.id, label: D.prettyRoom(p.label), sub: capFirst(bits.join(' · ')), icon: (D.prettyRoom(p.label).split(' ')[0] || 'RM').slice(0, 4) };
    }
    if (p.type === 'restroom') return { kind: 'place', id: p.id, label: label(p), sub: Number(p.floor) ? capFirst(D.floorName(p.floor)) : 'Restroom', icon: 'WC' };
    if (p.type === 'building') return { kind: 'place', id: p.id, label: p.label, sub: p.roomCount ? `Building · ${p.roomCount} listed rooms` : 'Building', icon: (D.buildingCode(p.label) || p.label).slice(0, 4).toUpperCase() };
    return { kind: 'place', id: p.id, label: label(p), sub: capFirst(p.type.replace(/_/g, ' ')), icon: '•' };
  }

  function searchPlaces(q, { forFrom = false } = {}) {
    const nq = norm(q); const ql = q.trim().toLowerCase();
    if (!nq) return [];
    const scored = [];
    const wantsRestroom = RESTROOM_Q.test(ql);
    for (const p of state.places) {
      if (!DEST_TYPES.has(p.type) && !(forFrom && (p.type === 'entrance'))) continue;
      let s = 0;
      if (p.type === 'room') {
        const id = norm(p.label); const digits = id.replace(/^[A-Z]+/, '');
        if (id === nq) s = 100; else if (id.startsWith(nq)) s = 90; else if (/^\d/.test(nq) && digits.startsWith(nq)) s = 80; else if (id.includes(nq)) s = 55;
      } else if (p.type === 'building') {
        const code = norm(D.buildingCode(p.label) || ''); const name = p.label.toLowerCase();
        if (code && code === nq) s = 98; else if (code && code.startsWith(nq) && nq.length >= 2) s = 75;
        else if (name.startsWith(ql)) s = 70; else if (ql.length >= 3 && name.includes(ql)) s = 60;
        if (s && p.roomCount) s += 3;
      } else if (p.type === 'restroom') {
        const b = state.buildings.get(p.parent_building);
        const bl = b ? b.label.toLowerCase() : '';
        if (wantsRestroom) s = 40;
        else if (ql.length >= 3 && bl.includes(ql) && /rest|wc|bath/i.test(ql + ' rest')) s = 0;
        if (s && b && ql.split(' ').some((w) => w.length > 2 && bl.includes(w))) s += 20;
      } else if (p.type === 'entrance' && forFrom) {
        if (ql.length >= 3 && label(p).toLowerCase().includes(ql)) s = 30;
      } else if (p.type === 'building_level') {
        if (ql.length >= 3 && p.label.toLowerCase().includes(ql)) s = 45;
      }
      if (s) scored.push({ s, p });
    }
    scored.sort((a, b) => b.s - a.s || a.p.label.localeCompare(b.p.label, undefined, { numeric: true }));
    const items = scored.slice(0, 8).map((x) => placeItem(x.p));
    if (wantsRestroom && !forFrom) items.unshift({ kind: 'nearest', id: 'restroom', label: 'Nearest restroom', sub: `Fastest from your start${state.accessible ? ' · step-free' : ''}`, icon: 'WC' });
    return items;
  }

  // Live mode: the C++ server ranks the matches (sorted key index + binary
  // search + merge sort, same scoring as searchPlaces above). Returns null to
  // keep the in-browser results (demo mode, empty query, or server error).
  async function toRemote(q) {
    if (!q.trim() || API.mode !== 'server') return null;
    let rows;
    try { rows = await API.searchPlaces(q, { limit: 8 }); } catch (_) { return null; }
    if (!rows) return null;
    const items = rows.map((r) => state.byId.get(r.id)).filter(Boolean).map(placeItem);
    if (RESTROOM_Q.test(q.trim().toLowerCase())) {
      items.unshift({ kind: 'nearest', id: 'restroom', label: 'Nearest restroom', sub: `Fastest from your start${state.accessible ? ' · step-free' : ''}`, icon: 'WC' });
    }
    return items;
  }

  function toSource(q) {
    if (q.trim()) return searchPlaces(q);
    const recents = store.get('recents', []).filter((id) => state.byId.has(id)).map((id) => ({ ...placeItem(state.byId.get(id)), sub: 'Recent' }));
    return [...recents, { kind: 'nearest', id: 'restroom', label: 'Nearest restroom', sub: 'Fastest from your start', icon: 'WC' }];
  }

  function fromSource(q) {
    const demo = API.mode === 'demo';
    if (demo) {
      const p = state.byId.get(CFG.DEMO_START);
      return [{ kind: 'place', id: CFG.DEMO_START, label: p ? label(p) : 'Transit Center', sub: 'Offline demo start (run the C++ server for any start)', icon: '★' }];
    }
    const fixed = [
      { kind: 'gps', id: 'gps', label: 'My location', sub: state.user ? 'Using your GPS' : 'Uses your device location', icon: '◎' },
      { kind: 'pick', id: 'pick', label: 'Choose on map', sub: 'Click anywhere on campus', icon: '✚' },
    ];
    if (!q.trim() || /^(my|me|loc|cur)/i.test(q.trim())) return fixed;
    return [...searchPlaces(q, { forFrom: true }), ...fixed];
  }

  class Combo {
    constructor(input, list, { source, onPick, remote = null }) {
      Object.assign(this, { input, list, source, onPick, remote, items: [], active: -1, seq: 0 });
      input.addEventListener('input', () => this.update());
      input.addEventListener('focus', () => { expandSheet(); input.select(); this.update(); });
      input.addEventListener('blur', () => setTimeout(() => this.close(), 120));
      input.addEventListener('keydown', (e) => {
        if (e.key === 'ArrowDown') { e.preventDefault(); if (list.hidden) this.update(); else this.move(1); }
        else if (e.key === 'ArrowUp') { e.preventDefault(); this.move(-1); }
        else if (e.key === 'Enter') { e.preventDefault(); this.pick(this.items[this.active]); }
        else if (e.key === 'Escape') { this.close(); input.blur(); }
      });
      list.addEventListener('mousedown', (e) => e.preventDefault());
      list.addEventListener('click', (e) => { const li = e.target.closest('li[data-i]'); if (li) this.pick(this.items[Number(li.dataset.i)]); });
    }
    update() {
      const q = this.input.value;
      const effective = this.input.matches(':focus') && this.input.dataset.shown === q ? '' : q;
      this.render(q, this.source(effective));
      // Ask the server too; a later keystroke makes an older answer stale.
      const token = ++this.seq;
      if (this.remote && effective.trim()) {
        this.remote(effective).then((items) => {
          if (items && token === this.seq && this.input.value === q && !this.list.hidden) this.render(q, items);
        });
      }
    }
    render(q, items) {
      this.items = items;
      this.active = this.items.length ? 0 : -1;
      const hl = (text) => {
        const raw = q.trim(); const i = raw ? text.toLowerCase().indexOf(raw.toLowerCase()) : -1;
        return i < 0 ? esc(text) : `${esc(text.slice(0, i))}<mark>${esc(text.slice(i, i + raw.length))}</mark>${esc(text.slice(i + raw.length))}`;
      };
      this.list.innerHTML = this.items.length
        ? this.items.map((it, i) => `<li role="option" id="${this.list.id}-${i}" data-i="${i}" aria-selected="${i === this.active}">
            <span class="sug-icon ${it.kind}">${esc(it.icon)}</span>
            <span class="sug-text"><b>${hl(it.label)}</b><small>${esc(it.sub || '')}</small></span></li>`).join('')
        : (q.trim() ? `<li class="sug-empty">No match for "${esc(q)}". Try a room like GMCS 314 or a building code like LH.</li>` : '');
      const open = !!this.list.innerHTML;
      this.list.hidden = !open;
      this.input.setAttribute('aria-expanded', String(open));
      this.input.setAttribute('aria-activedescendant', this.active >= 0 ? `${this.list.id}-${this.active}` : '');
    }
    move(d) {
      if (!this.items.length) return;
      this.active = (this.active + d + this.items.length) % this.items.length;
      this.list.querySelectorAll('li[role="option"]').forEach((li, i) => li.setAttribute('aria-selected', String(i === this.active)));
      this.list.querySelector(`#${this.list.id}-${this.active}`)?.scrollIntoView({ block: 'nearest' });
      this.input.setAttribute('aria-activedescendant', `${this.list.id}-${this.active}`);
    }
    pick(it) { if (!it) return; this.close(); this.input.blur(); this.onPick(it); }
    close() { this.list.hidden = true; this.input.setAttribute('aria-expanded', 'false'); }
  }

  let toCombo; let fromCombo;

  // An "entrance anchor" start (e.g. the offline demo's Transit Center start)
  // isn't a listed place itself; show the building it belongs to.
  function placeFor(id) {
    return state.byId.get(id) || state.byId.get(String(id).replace(/_entrance_anchor$/, '')) || null;
  }

  function fromText() {
    if (state.from.kind === 'gps') return 'My location';
    if (state.from.kind === 'point') return 'Point on map';
    const p = placeFor(state.from.id);
    return p ? label(p) : state.from.id;
  }
  function syncInputs() {
    $('fromInput').value = fromText(); $('fromInput').dataset.shown = $('fromInput').value;
    const t = state.to && state.byId.get(state.to);
    $('toInput').value = t ? label(t) : ''; $('toInput').dataset.shown = $('toInput').value;
    $('clearTo').hidden = !state.to;
  }

  function setFrom(from, { route = true } = {}) {
    state.from = from;
    drawPoint();
    syncInputs();
    if (from.kind === 'gps') startWatch();
    if (route && state.to) requestRoute();
  }
  function setTo(id) {
    if (!state.byId.has(id)) { toast('That place is not in the map data.', 'error'); return; }
    state.to = id;
    syncInputs();
    requestRoute();
  }

  // ------------------------------------------------------------ routing
  async function startParam() {
    if (API.mode === 'demo') return CFG.DEMO_START;
    if (state.from.kind === 'node') return state.from.id;
    if (state.from.kind === 'point') return `${state.from.lat.toFixed(6)},${state.from.lng.toFixed(6)}`;
    setLoading(true, 'Finding your location…');
    const u = await waitForFix();
    if (!u) throw new Error('Need your location to start. Allow location, or set a starting point with "Choose on map".');
    return `${u.lat.toFixed(6)},${u.lng.toFixed(6)}`;
  }

  async function requestRoute() {
    if (!state.to) return;
    const id = ++state.reqId;
    try {
      const start = await startParam();
      if (id !== state.reqId) return;
      if (start === state.to) { toast("You're already there."); return; }
      setLoading(true);
      const r = await API.getRoute(start, state.to, { accessible: state.accessible });
      if (id !== state.reqId) return; // a newer request replaced this one
      applyRoute(r);
    } catch (err) {
      if (id !== state.reqId) return;
      toast(err.message, 'error', 7000);
    } finally {
      if (id === state.reqId) setLoading(false);
    }
  }

  async function findNearest(type) {
    const id = ++state.reqId;
    try {
      const start = await startParam();
      if (id !== state.reqId) return;
      setLoading(true, 'Checking the closest restrooms…');
      const r = await API.getNearest(start, type, { accessible: state.accessible });
      if (id !== state.reqId) return;
      state.to = r.goal.id; syncInputs();
      applyRoute(r);
      toast(`Nearest: ${label(state.byId.get(r.goal.id) || r.goal)}, about ${fmtDur(totalSeconds(r))} away.`);
    } catch (err) {
      if (id !== state.reqId) return;
      toast(err.message, 'error', 7000);
    } finally {
      if (id === state.reqId) setLoading(false);
    }
  }

  const totalSeconds = (r) => r.seconds + (Number(r.snap?.from?.seconds) || 0);

  function applyRoute(r) {
    state.route = r;
    state.steps = D.buildSteps(r, state.buildings, { units: state.units });
    exitSteps();
    drawRoute(r);
    renderRoute();
    showPanel('route');
    saveRecent(state.to);
    updateUrl();
    const goal = r.nodes[r.nodes.length - 1];
    const gb = goal.type === 'building' ? goal.id : goal.parent_building;
    selectMarker(gb);
    const allInside = r.nodes.every((n) => D.zoneOf(n) !== 'outdoor');
    if (gb && state.buildings.has(gb)) showBuilding(gb, { switchView: allInside });
    if (!allInside) { setView('map'); fitRoute(); }
    if (r.snap?.from?.meters > 400) toast(`Your start is ${fmtDist(r.snap.from.meters)} from the nearest campus path, so the route begins there.`, '', 6000);
    expandSheet();
  }

  function renderEta() {
    const r = state.route; if (!r) return;
    const total = totalSeconds(r);
    $('etaTotal').textContent = fmtDur(total);
    const facts = D.routeFacts(r);
    $('etaSub').innerHTML = `${facts.outdoorMeters > 1 ? `${esc(fmtDist(facts.outdoorMeters))} walk · ` : ''}arrive around <b>${fmtClock(new Date(Date.now() + total * 1000))}</b>`;
  }

  function renderRoute() {
    const r = state.route;
    const facts = D.routeFacts(r);
    const steps = state.steps;
    const outSec = steps.filter((s) => s.zone === 'outdoor' || s.icon === 'through').reduce((a, s) => a + s.seconds, 0);
    const inSteps = steps.filter((s) => s.zone !== 'outdoor' && s.icon !== 'through');
    const inSec = inSteps.reduce((a, s) => a + s.seconds, 0);
    const goal = r.nodes[r.nodes.length - 1];
    const gb = state.buildings.get(goal.type === 'building' ? goal.id : goal.parent_building);
    const enter = steps.find((s) => s.icon === 'enter');
    const vertical = steps.filter((s) => /elevator|up|down/.test(s.icon) && s.zone !== 'outdoor').pop();

    const legs = [];
    if (outSec > 0.5) {
      legs.push(`<div class="leg"><span class="leg-icon" aria-hidden="true"><svg viewBox="0 0 24 24"><path d="${ICONS.walk}"/></svg></span>
        <div class="leg-body"><b>${esc(fmtDur(outSec))}</b> outside · ${esc(fmtDist(facts.outdoorMeters))}
        <div class="muted">From ${esc(fromText())}${r.snap?.from ? ` (joins the path ${esc(fmtDist(r.snap.from.meters))} away)` : ''}</div></div></div>`);
    }
    if (inSec > 0.5 || enter) {
      const what = [enter?.detail, vertical?.text?.replace(/^Take the /, 'then ')].filter(Boolean).join(', ');
      legs.push(`<div class="leg"><span class="leg-icon" aria-hidden="true"><svg viewBox="0 0 24 24"><path d="${ICONS.building}"/></svg></span>
        <div class="leg-body"><b>${esc(fmtDur(inSec))}</b> inside ${esc(gb ? bShort(gb) : '')}
        <div class="muted">${esc(capFirst(what) || (goal.type === 'building' ? 'To the entrance' : ''))}</div></div></div>`);
    }
    $('legs').innerHTML = legs.join('');

    const through = steps.filter((s) => s.icon === 'through').length;
    $('badges').innerHTML = [
      r.accessible ? '<span class="badge ok">Step-free</span>' : '',
      !r.accessible && facts.usesStairs ? '<button class="badge warn" data-act="stepfree" title="Switch on step-free routing">Uses stairs/steps · avoid</button>' : '',
      facts.usesElevator ? '<span class="badge">Elevator</span>' : '',
      through ? `<span class="badge" title="The fastest path cuts through ${through} building${through > 1 ? 's' : ''}">Through ${through} building${through > 1 ? 's' : ''}</span>` : '',
    ].join('');
    $('unitsBtn').textContent = state.units === 'metric' ? 'm' : 'ft';
    $('routeNote').textContent = facts.indoorEstimate
      ? 'Outdoor paths follow SDSU’s mapped walkways. Indoor times and some room floors are estimates (no public floor plans).'
      : 'Outdoor paths follow SDSU’s mapped walkways.';
    renderEta();
    renderSteps();
  }

  const ICONS = {
    start: 'M12 7a5 5 0 1 0 0 10 5 5 0 0 0 0-10Z',
    walk: 'M13.5 5.5a2 2 0 1 0 0-4 2 2 0 0 0 0 4ZM9.8 8.9 7 23h2.1l1.8-8 2.1 2v6h2v-7.5l-2.1-2 .6-3A7.3 7.3 0 0 0 19 13v-2a5.2 5.2 0 0 1-4.4-2.4l-1-1.6a2 2 0 0 0-1.7-1 2 2 0 0 0-.8.2L6 8.3V13h2V9.6l1.8-.7',
    left: 'M10 6 4 12l6 6v-4h5a3 3 0 0 1 3 3v3h2v-3a5 5 0 0 0-5-5h-5V6Z',
    right: 'M14 6l6 6-6 6v-4H9a3 3 0 0 0-3 3v3H4v-3a5 5 0 0 1 5-5h5V6Z',
    through: 'M3 21V5l8-3v19H3Zm10 0V8h8v13h-8Zm2-6h4l-1.5-1.5L19 12l4 4-4 4-1.5-1.5L19 17h-4v-2Z',
    enter: 'M5 21V4a1 1 0 0 1 1-1h12a1 1 0 0 1 1 1v17h2v2H3v-2h2Zm9-10v2h2v-2h-2Z',
    up: 'M3 21v-3h4v-4h4v-4h4V6h6v3h-3v4h-4v4h-4v4H3Z',
    down: 'M21 21v-3h-4v-4h-4v-4H9V6H3v3h3v4h4v4h4v4h7Z',
    elevator: 'M5 3h14a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2Zm4 4-3 4h6L9 7Zm6 10 3-4h-6l3 4Z',
    arrive: 'M12 2a7 7 0 0 0-7 7c0 5.2 7 13 7 13s7-7.8 7-13a7 7 0 0 0-7-7Zm0 9.5a2.5 2.5 0 1 1 0-5 2.5 2.5 0 0 1 0 5Z',
    building: 'M12 3 2 8v2h20V8L12 3Zm-7 9v6H3v3h18v-3h-2v-6h-3v6h-2.5v-6h-3v6H8v-6H5Z',
  };

  function renderSteps() {
    $('steps').innerHTML = state.steps.map((s, i) => {
      const meta = [s.detail, s.seconds >= 1 ? `~${fmtDur(s.seconds)}` : ''].filter(Boolean).join(' · ');
      return `<li data-step="${i}" class="${i === state.step ? 'active' : ''}" tabindex="0">
        <span class="step-icon"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="${ICONS[s.icon] || ICONS.walk}"/></svg></span>
        <span class="step-text">${esc(s.text)}${meta ? `<small>${esc(meta)}</small>` : ''}</span></li>`;
    }).join('');
  }

  // ------------------------------------------------------------ step-by-step
  function enterStep(i) {
    if (!state.steps.length) return;
    state.step = Math.max(0, Math.min(state.steps.length - 1, i));
    const s = state.steps[state.step];
    $('stepper').hidden = false;
    $('stepCount').textContent = `Step ${state.step + 1} of ${state.steps.length}`;
    $('stepText').textContent = s.text;
    $('prevStep').disabled = state.step === 0;
    $('nextStep').disabled = state.step === state.steps.length - 1;
    document.querySelectorAll('#steps li').forEach((li) => li.classList.toggle('active', Number(li.dataset.step) === state.step));
    document.querySelector(`#steps li[data-step="${state.step}"]`)?.scrollIntoView({ block: 'nearest', behavior: 'smooth' });

    // highlight on the map
    stepLayer.clearLayers();
    const r = state.route;
    const pts = s.nodes.map((k) => r.nodes[k]).filter(Boolean).map((n) => [n.lat, n.lng]);
    if (s.extra && r.snap?.from) pts.unshift([r.snap.from.lat, r.snap.from.lng]);
    const indoorStep = s.zone !== 'outdoor' && s.icon !== 'through' && s.building && state.buildings.has(s.building)
      && pts.every((p) => D.meters({ lat: p[0], lng: p[1] }, pts[0] ? { lat: pts[0][0], lng: pts[0][1] } : { lat: p[0], lng: p[1] }) < 80);
    if (pts.length > 1) L.polyline(pts, { color: '#a6192e', weight: 8, opacity: 0.9, lineCap: 'round', lineJoin: 'round', interactive: false }).addTo(stepLayer);
    if (pts.length) L.circleMarker(pts[pts.length - 1], { radius: 7, color: '#fff', weight: 3, fillColor: '#a6192e', fillOpacity: 1, interactive: false }).addTo(stepLayer);

    if (indoorStep && /enter|up|down|elevator|arrive|walk|start/.test(s.icon) && s.zone !== 'outdoor') {
      showBuilding(s.building, { switchView: true, stepIndex: state.step });
    } else {
      setView('map');
      if (pts.length > 1) map.fitBounds(L.latLngBounds(pts), { padding: [80, 80], maxZoom: 19 });
      else if (pts.length) map.flyTo(pts[0], Math.max(map.getZoom(), 18), { duration: 0.5 });
    }
    if (isPhone()) collapseSheet(true);
  }

  function exitSteps() {
    state.step = -1;
    $('stepper').hidden = true;
    stepLayer.clearLayers();
    document.querySelectorAll('#steps li.active').forEach((li) => li.classList.remove('active'));
    if (state.route && state.bvBuilding) showBuilding(state.bvBuilding, { switchView: false });
  }

  function closeRoute() {
    state.reqId++; setLoading(false);
    state.route = null; state.to = null; state.steps = [];
    exitSteps(); routeLayer.clearLayers(); selectMarker(null);
    syncInputs(); showPanel('home'); updateUrl();
    if (state.bvBuilding) showBuilding(state.bvBuilding, { switchView: false });
  }

  // ------------------------------------------------------------ building view
  let bview;
  function fillBuildingSelect() {
    const list = [...state.buildings.values()].sort((a, b) => a.label.localeCompare(b.label));
    $('bldSelect').innerHTML = list.map((b) => `<option value="${esc(b.id)}">${esc(b.label)}${b.roomCount ? ` · ${b.roomCount} rooms` : ''}</option>`).join('');
  }

  /** What to light up in a building for the current route (and step). */
  function routeHighlight(bId, stepIndex) {
    const r = state.route; if (!r) return {};
    const hl = {};
    const inB = (n) => (n.type === 'building' ? n.id : n.parent_building) === bId;
    const first = r.nodes[0]; const last = r.nodes[r.nodes.length - 1];
    if (inB(last)) hl.goal = last.id;
    if (inB(first)) hl.start = first.id;
    // the entrance we come in by / leave by
    const doorsIn = r.nodes.filter((n) => inB(n) && (n.type === 'entrance' || n.type === 'entrance_anchor'));
    if (hl.goal && doorsIn.length) hl.entry = doorsIn[0].floor;
    if (hl.start && doorsIn.length) hl.exit = doorsIn[doorsIn.length - 1].floor;
    const f = (n) => Number(n.floor);
    const span = (a, b) => { const lo = Math.min(a, b); const hi = Math.max(a, b); const out = []; for (let x = Math.ceil(lo); x <= Math.floor(hi); x++) if (x !== 0) out.push(x); return out; };
    hl.floors = [];
    if (hl.goal && Number.isFinite(f(last)) && f(last) !== 0) hl.floors.push(...span(hl.entry != null ? Number(hl.entry) : f(last), f(last)));
    if (hl.start && Number.isFinite(f(first)) && f(first) !== 0) hl.floors.push(...span(hl.exit != null ? Number(hl.exit) : f(first), f(first)));
    const v = state.steps.filter((s) => s.building === bId && /elevator|up|down/.test(s.icon)).pop();
    if (v) hl.via = /elevator/.test(v.text) ? 'by elevator' : /stairs/.test(v.text) ? 'by stairs' : '';
    if (stepIndex != null && stepIndex >= 0) {
      const s = state.steps[stepIndex];
      const ns = s.nodes.map((k) => r.nodes[k]).filter((n) => n && inB(n) && Number.isFinite(f(n)) && f(n) !== 0);
      if (ns.length) {
        const fl = ns.map(f);
        hl.floors = span(Math.min(...fl), Math.max(...fl));
        if (s.icon !== 'enter') hl.entry = null;
      }
    }
    return hl;
  }

  function showBuilding(bId, { switchView = true, stepIndex = null } = {}) {
    const b = state.buildings.get(bId);
    if (!b) return;
    state.bvBuilding = bId;
    $('bldSelect').value = bId;
    const info = bview.render(b, state, routeHighlight(bId, stepIndex));
    const levels = info ? info.entryLevels.map(D.floorName) : [];
    $('bvSub').textContent = [
      b.roomCount ? `${b.roomCount} listed room${b.roomCount > 1 ? 's' : ''}` : 'No listed classrooms',
      levels.length ? `Entrances: ${levels.join(', ')}` : '',
    ].filter(Boolean).join(' · ');
    $('buildingTab').textContent = `Inside ${bShort(b)}`;
    if (switchView) setView('building');
  }

  // ------------------------------------------------------------ panels, home, status
  function showPanel(which) {
    $('homeView').hidden = which !== 'home';
    $('routeView').hidden = which !== 'route';
    $('scheduleView').hidden = which !== 'schedule';
    if (which === 'home') renderHome();
  }

  function renderHome() {
    const recents = store.get('recents', []).filter((id) => state.byId.has(id));
    $('recentWrap').hidden = !recents.length;
    $('recentChips').innerHTML = recents.map((id) => `<button class="chip" data-to="${esc(id)}">${esc(label(state.byId.get(id)))}</button>`).join('');
    const list = [...state.buildings.values()].filter((b) => b.roomCount).sort((a, b) => b.roomCount - a.roomCount || a.label.localeCompare(b.label));
    $('bldList').innerHTML = list.map((b) => `<button class="bld-btn" data-building="${esc(b.id)}">
      <span class="bld-code">${esc((D.buildingCode(b.label) || bShort(b)).slice(0, 5))}</span>
      <span><b>${esc(b.label.replace(/\s*\([^)]*\)\s*$/, ''))}</b><small>${b.roomCount} listed room${b.roomCount > 1 ? 's' : ''}</small></span></button>`).join('');
    const counts = { room: 0, restroom: 0, building: 0 };
    state.places.forEach((p) => { if (p.type in counts) counts[p.type]++; });
    $('dataNote').textContent = state.meta
      ? `${counts.building} buildings, ${counts.room} rooms and ${counts.restroom} restrooms from ${state.meta.name || 'the campus graph'} (v${state.meta.version || '?'}).`
      : '';
  }

  // ------------------------------------------------------------ schedule BST UI
  function fillSchedulePlaces() {
    const scheduleTypes = new Set([...DEST_TYPES, 'entrance', 'entrance_anchor']);
    const options = state.places.filter((p) => scheduleTypes.has(p.type))
      .sort((a, b) => label(a).localeCompare(label(b), undefined, { numeric: true }));
    $('schedulePlaces').innerHTML = options.map((p) => `<option value="${esc(p.id)}" label="${esc(label(p))}"></option>`).join('');
  }

  function timeInputValue(date = new Date()) {
    return `${String(date.getHours()).padStart(2, '0')}:${String(date.getMinutes()).padStart(2, '0')}`;
  }

  function scheduleDefaultStart() {
    if (state.from.kind === 'node') return state.from.id;
    if (state.from.kind === 'point') return `${state.from.lat.toFixed(6)},${state.from.lng.toFixed(6)}`;
    if (state.user) return `${state.user.lat.toFixed(6)},${state.user.lng.toFixed(6)}`;
    return '';
  }

  function setScheduleMessage(text = '', type = '') {
    const el = $('scheduleMessage');
    el.textContent = text;
    el.className = `schedule-message${type ? ` ${type}` : ''}`;
  }

  function addScheduleRow(classValue = '', timeValue = '') {
    const row = document.createElement('div');
    row.className = 'schedule-row';
    const classInput = document.createElement('input');
    classInput.className = 'schedule-class'; classInput.type = 'text'; classInput.setAttribute('list', 'schedulePlaces');
    classInput.placeholder = 'e.g. GMCS601'; classInput.autocomplete = 'off'; classInput.value = classValue;
    const timeInput = document.createElement('input');
    timeInput.className = 'schedule-time'; timeInput.type = 'time'; timeInput.value = timeValue;
    const remove = document.createElement('button');
    remove.className = 'schedule-remove'; remove.type = 'button'; remove.title = 'Remove class'; remove.setAttribute('aria-label', 'Remove class'); remove.textContent = '×';
    remove.addEventListener('click', () => {
      row.remove();
      if (!$('scheduleRows').children.length) addScheduleRow();
    });
    row.append(classInput, timeInput, remove);
    $('scheduleRows').appendChild(row);
    return row;
  }

  function openSchedule() {
    showPanel('schedule');
    if (!$('scheduleStart').value) $('scheduleStart').value = scheduleDefaultStart();
    if (!$('scheduleNow').value) $('scheduleNow').value = timeInputValue();
    if (!$('scheduleRows').children.length) addScheduleRow();
    $('scheduleAccessible').checked = state.accessible;
    setScheduleMessage();
    expandSheet();
  }

  function scheduleEntries() {
    const rows = [...$('scheduleRows').querySelectorAll('.schedule-row')];
    const entries = [];
    for (const row of rows) {
      const className = row.querySelector('.schedule-class').value.trim();
      const time = row.querySelector('.schedule-time').value;
      if (!className && !time) continue;
      if (!className || !time) throw new Error('Every schedule row needs both a class and a time.');
      entries.push({ class: className, time });
    }
    if (!entries.length) throw new Error('Add at least one class to your schedule.');
    return entries;
  }

  async function requestNextClass() {
    const requestId = ++state.reqId;
    try {
      const start = $('scheduleStart').value.trim() || await startParam();
      const now = $('scheduleNow').value;
      if (!now) throw new Error('Choose the current time first.');
      const entries = scheduleEntries();
      const accessible = $('scheduleAccessible').checked;
      setLoading(true, 'Searching your schedule…');
      const result = await API.getNextClass(start, now, entries, { accessible });
      if (requestId !== state.reqId) return;
      if (!result.found) {
        setScheduleMessage(result.message || 'There are no remaining classes today.', 'ok');
        return;
      }
      state.accessible = accessible;
      store.set('accessible', state.accessible);
      $('stepFree').checked = state.accessible;
      const point = /^(-?\d+(?:\.\d+)?),\s*(-?\d+(?:\.\d+)?)$/.exec(start);
      state.from = point
        ? { kind: 'point', lat: Number(point[1]), lng: Number(point[2]) }
        : { kind: 'node', id: result.start.id };
      state.to = result.goal.id;
      drawPoint(); syncInputs();
      applyRoute(result);
      toast(`Next class: ${result.next_class.class} at ${result.next_class.time}.`);
    } catch (err) {
      if (requestId === state.reqId) setScheduleMessage(err.message, 'error');
    } finally {
      if (requestId === state.reqId) setLoading(false);
    }
  }

  function saveRecent(id) {
    if (!id) return;
    store.set('recents', [id, ...store.get('recents', []).filter((x) => x !== id)].slice(0, 6));
  }

  function setLoading(on, text = 'Finding the fastest route…') {
    $('loading').hidden = !on;
    $('loadingText').textContent = text;
  }

  function setStatus(mode, reason) {
    const s = $('status');
    s.dataset.state = mode;
    s.textContent = { server: 'Live backend', demo: 'Offline demo', error: 'No data' }[mode] || mode;
    s.title = mode === 'demo'
      ? `Couldn't reach the C++ server (${reason || 'not running'}). Using routes pre-computed by the backend, starting at the Transit Center. Start the C++ server for live routing.`
      : mode === 'server' ? 'Routes come live from the C++ A* server' : reason || '';
  }

  function setView(v) {
    state.view = v;
    document.querySelectorAll('.view-tabs [data-view]').forEach((b) => b.setAttribute('aria-selected', String(b.dataset.view === v)));
    $('map').hidden = v !== 'map';
    $('building').hidden = v !== 'building';
    $('mapControls').hidden = v !== 'map';
    if (v === 'map') setTimeout(() => { map.invalidateSize(); declutterLabels(); }, 0);
    if (v !== 'map' && document.body.classList.contains('picking')) endPick();
    if (v === 'building' && !state.bvBuilding) {
      const gm = [...state.buildings.values()].sort((a, b) => b.roomCount - a.roomCount)[0];
      if (gm) showBuilding(gm.id, { switchView: false });
    }
  }

  function setAccessible(on, reroute = true) {
    state.accessible = !!on;
    store.set('accessible', state.accessible);
    $('stepFree').checked = state.accessible;
    if (reroute && state.to) requestRoute();
  }

  // ------------------------------------------------------------ URL + sharing
  function updateUrl() {
    try {
      const url = new URL(location.href);
      ['to', 'from', 'room', 'step_free'].forEach((k) => url.searchParams.delete(k));
      if (state.to) {
        url.searchParams.set('to', state.to);
        if (state.from.kind === 'node') url.searchParams.set('from', state.from.id);
        if (state.from.kind === 'point') url.searchParams.set('from', `${state.from.lat.toFixed(6)},${state.from.lng.toFixed(6)}`);
        if (state.accessible) url.searchParams.set('step_free', '1');
      }
      history.replaceState(null, '', url);
    } catch (_) { /* sandboxed */ }
  }

  function applyUrl() {
    let p; try { p = new URLSearchParams(location.search); } catch (_) { return; }
    if (p.get('step_free') === '1') setAccessible(true, false);
    const from = p.get('from');
    if (from && API.mode !== 'demo') {
      const m = /^(-?\d+(?:\.\d+)?),(-?\d+(?:\.\d+)?)$/.exec(from);
      if (m) setFrom({ kind: 'point', lat: Number(m[1]), lng: Number(m[2]) }, { route: false });
      else if (state.byId.has(from)) setFrom({ kind: 'node', id: from }, { route: false });
    }
    let to = p.get('to') || p.get('room');
    if (to && !state.byId.has(to)) {
      const hit = state.places.find((x) => x.type === 'room' && norm(x.label) === norm(to));
      to = hit ? hit.id : null;
      if (!hit) toast(`"${p.get('to') || p.get('room')}" isn't in the map data.`, 'error');
    }
    if (to) setTo(to);
  }

  async function share() {
    updateUrl();
    const url = location.href;
    try {
      if (navigator.share && isPhone()) { await navigator.share({ title: 'SDSU Wayfinder', text: `Directions to ${$('toInput').value}`, url }); return; }
      await navigator.clipboard.writeText(url);
      toast(state.from.kind === 'gps' ? 'Link copied. It starts from whoever opens it.' : 'Link copied.');
    } catch (_) {
      toast(url, '', 8000);
    }
  }

  // ------------------------------------------------------------ bottom sheet (phones)
  function collapseSheet(on) { if (isPhone()) $('panel').classList.toggle('collapsed', on); }
  function expandSheet() { collapseSheet(false); }

  // ------------------------------------------------------------ events
  function bindEvents() {
    toCombo = new Combo($('toInput'), $('toList'), {
      source: toSource,
      remote: toRemote,
      onPick: (it) => {
        if (it.kind === 'nearest') findNearest('restroom');
        else setTo(it.id);
      },
    });
    fromCombo = new Combo($('fromInput'), $('fromList'), {
      source: fromSource,
      onPick: (it) => {
        if (it.kind === 'gps') { setFrom({ kind: 'gps' }); locate(); }
        else if (it.kind === 'pick') { syncInputs(); startPick(); }
        else setFrom({ kind: 'node', id: it.id });
      },
    });
    $('fromInput').addEventListener('blur', () => setTimeout(syncInputs, 150));
    $('swapBtn').addEventListener('click', () => {
      if (API.mode === 'demo') { toast('The offline demo always starts at the Transit Center.'); return; }
      if (!state.to) { toast('Pick a destination first.'); return; }
      const oldFrom = state.from; const oldTo = state.to;
      if (oldFrom.kind !== 'node') { toast('Choose a place as the start to swap (GPS or map points can\'t be a destination).'); return; }
      state.from = { kind: 'node', id: oldTo }; state.to = oldFrom.id;
      drawPoint(); syncInputs(); requestRoute();
    });
    $('clearTo').addEventListener('click', () => { if (state.route) closeRoute(); state.to = null; syncInputs(); $('toInput').focus(); });
    $('stepFree').checked = state.accessible;
    $('stepFree').addEventListener('change', (e) => setAccessible(e.target.checked));
    $('nearestRestroom').addEventListener('click', () => findNearest('restroom'));
    $('openSchedule').addEventListener('click', openSchedule);
    $('closeSchedule').addEventListener('click', () => showPanel('home'));
    $('addScheduleRow').addEventListener('click', () => addScheduleRow());
    $('nextClassBtn').addEventListener('click', requestNextClass);
    $('scheduleAccessible').addEventListener('change', (e) => { state.accessible = e.target.checked; });

    document.addEventListener('click', (e) => {
      const to = e.target.closest('[data-to]');
      if (to) { setTo(to.dataset.to); return; }
      const bb = e.target.closest('[data-building]');
      if (bb) {
        const b = state.buildings.get(bb.dataset.building);
        showBuilding(b.id);
        selectMarker(b.id);
        map.setView([b.lat, b.lng], Math.max(map.getZoom(), 18));
        if (isPhone()) collapseSheet(true);
        return;
      }
      const act = e.target.closest('#badges [data-act="stepfree"]');
      if (act) setAccessible(true);
    });

    $('steps').addEventListener('click', (e) => { const li = e.target.closest('li[data-step]'); if (li) enterStep(Number(li.dataset.step)); });
    $('steps').addEventListener('keydown', (e) => { const li = e.target.closest('li[data-step]'); if (li && e.key === 'Enter') enterStep(Number(li.dataset.step)); });
    $('startSteps').addEventListener('click', () => enterStep(0));
    $('prevStep').addEventListener('click', () => enterStep(state.step - 1));
    $('nextStep').addEventListener('click', () => enterStep(state.step + 1));
    $('exitSteps').addEventListener('click', exitSteps);
    $('closeRoute').addEventListener('click', closeRoute);
    $('shareBtn').addEventListener('click', share);
    $('unitsBtn').addEventListener('click', () => {
      state.units = state.units === 'metric' ? 'imperial' : 'metric';
      store.set('units', state.units);
      if (state.route) { state.steps = D.buildSteps(state.route, state.buildings, { units: state.units }); renderRoute(); }
    });
    $('bldSelect').addEventListener('change', (e) => {
      showBuilding(e.target.value);
      const b = state.buildings.get(e.target.value);
      if (b) selectMarker(b.id);
    });

    document.querySelectorAll('.view-tabs [data-view]').forEach((b) => b.addEventListener('click', () => setView(b.dataset.view)));
    $('locateBtn').addEventListener('click', locate);
    $('layerBtn').addEventListener('click', toggleLayer);
    $('campusBtn').addEventListener('click', () => map.flyTo(CFG.CAMPUS_CENTER, isPhone() ? CFG.DEFAULT_ZOOM - 0.5 : CFG.DEFAULT_ZOOM, { duration: 0.6 }));
    $('cancelPick').addEventListener('click', () => { endPick(); syncInputs(); });
    $('sheetHandle').addEventListener('click', () => $('panel').classList.toggle('collapsed'));

    document.addEventListener('keydown', (e) => {
      const typing = /INPUT|SELECT|TEXTAREA/.test(document.activeElement?.tagName);
      if (e.key === '/' && !typing) { e.preventDefault(); $('toInput').focus(); }
      if (e.key === 'Escape') { if (document.body.classList.contains('picking')) { endPick(); syncInputs(); } else if (state.step >= 0) exitSteps(); }
      if (state.step >= 0 && !typing) {
        if (e.key === 'ArrowRight') enterStep(state.step + 1);
        if (e.key === 'ArrowLeft') enterStep(state.step - 1);
      }
    });
  }

  // ------------------------------------------------------------ boot
  async function init() {
    initMap();
    bview = BV.create($('floors'), { onPlaceClick: (id) => setTo(id) });
    bindEvents();
    if (isPhone()) $('panel').classList.add('collapsed');
    syncInputs();
    try {
      const { data, mode, reason } = await API.getPlaces();
      setStatus(mode, reason);
      setPlaces(data);
      if (mode === 'demo') {
        state.from = { kind: 'node', id: CFG.DEMO_START };
        syncInputs();
      toast('Offline demo: routes start at the Transit Center. Start the C++ server for live routing.', '', 6000);
      }
    } catch (err) {
      setStatus('error', err.message);
      toast(`Couldn't load the campus data: ${err.message}`, 'error', 8000);
      return;
    }
    applyUrl();
    setInterval(renderEta, 30000); // keep "arrive around …" current
  }

  init();
})();
