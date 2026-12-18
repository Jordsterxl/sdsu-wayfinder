// ---------------------------------------------------------------------------
// Frontend settings. This is the only file you should need to touch to point
// the UI at a different backend.
// ---------------------------------------------------------------------------
window.APP_CONFIG = {
  // Where the C++ server is running. '' = same place the page was loaded from
  // (that's the case when you open http://localhost:8000).
  // If you host the frontend elsewhere, put e.g. 'http://localhost:8000'.
  // You can also override it in the URL: index.html?api=http://localhost:5000
  API_BASE_URL: '',

  ENDPOINTS: {
    places: '/api/places',   // GET -> buildings, rooms, restrooms, entrances, levels
    route: '/api/route',     // GET ?start=<id|lat,lng>&goal=<id>[&accessible=1]
    nearest: '/api/nearest', // GET ?start=<id|lat,lng>&type=restroom[&accessible=1]
    scheduleNext: '/api/schedule/next', // GET ?start=...&now=HH:MM&schedule=<JSON>[&accessible=1]
    search: '/api/search',   // GET ?q=<text>[&limit=8] -> ranked place ids (binary search + merge sort)
  },
  REQUEST_TIMEOUT_MS: 10000,

  // Map
  CAMPUS_CENTER: [32.7755, -117.0711],
  DEFAULT_ZOOM: 17,
  OFF_CAMPUS_METERS: 2500,    // farther than this = "you're off campus"

  // Shifts "My location" by a fixed amount, in meters (north: + north / - south,
  // east: + east / - west). Set both to 0 on a device whose location is
  // already accurate (e.g. a phone with GPS).
  GPS_OFFSET_METERS: { north: -115, east: 10 },

  // Starting point used by the offline demo (no server): routes in the
  // snapshot all start here.
  DEMO_START: 'building_013_transit_center_entrance_anchor',

  DEFAULT_UNITS: 'imperial',  // 'imperial' (ft/mi) or 'metric' (m/km)
};
