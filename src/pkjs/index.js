const MessageKeys = require('message_keys');

// Set to true only for emulator testing; keep false for release so device GPS is used.
const FORCE_SHANGHAI_LOCATION = false;
const SHANGHAI_COORDS = Object.freeze({
  latitude: 31.2304,
  longitude: 121.4737,
});

const LOCATION_SCALE = 1000000;
const CACHE_KEY = 'solunar_location_cache_v1';
const CACHE_MAX_AGE_MS = 6 * 60 * 60 * 1000; // 6 hours
const REQUEST_DEBOUNCE_MS = 10 * 60 * 1000;  // 10 minutes
const MIN_DELTA_E6 = 25000;                  // ~2.5 km

let lastSentLatE6 = null;
let lastSentLonE6 = null;
let geolocationInFlight = false;

function loadCache() {
  try {
    const raw = localStorage.getItem(CACHE_KEY);
    if (!raw) {
      return null;
    }
    const parsed = JSON.parse(raw);
    if (typeof parsed.latE6 === 'number' && typeof parsed.lonE6 === 'number' && typeof parsed.ts === 'number') {
      return parsed;
    }
  } catch (e) {
    // Ignore storage errors
  }
  return null;
}

function saveCache(latE6, lonE6) {
  try {
    localStorage.setItem(CACHE_KEY, JSON.stringify({
      latE6: latE6,
      lonE6: lonE6,
      ts: Date.now(),
    }));
  } catch (e) {
    // Ignore storage errors
  }
}

function sendLocationE6(latE6, lonE6, forceSend) {
  if (!forceSend && lastSentLatE6 !== null && lastSentLonE6 !== null) {
    if (Math.abs(latE6 - lastSentLatE6) < MIN_DELTA_E6 &&
        Math.abs(lonE6 - lastSentLonE6) < MIN_DELTA_E6) {
      return;
    }
  }

  const payload = {};
  payload[MessageKeys.LatitudeE6] = latE6;
  payload[MessageKeys.LongitudeE6] = lonE6;

  Pebble.sendAppMessage(payload, () => {
    lastSentLatE6 = latE6;
    lastSentLonE6 = lonE6;
  }, (err) => {
    console.log('Location send failed: ' + (err && err.error ? err.error.message : 'unknown'));
  });
}

function fetchFreshLocation(forceSend, fallbackCache) {
  if (FORCE_SHANGHAI_LOCATION) {
    const latE6 = Math.round(SHANGHAI_COORDS.latitude * LOCATION_SCALE);
    const lonE6 = Math.round(SHANGHAI_COORDS.longitude * LOCATION_SCALE);
    saveCache(latE6, lonE6);
    sendLocationE6(latE6, lonE6, forceSend);
    return;
  }

  if (geolocationInFlight) {
    return;
  }

  if (!navigator || !navigator.geolocation) {
    if (fallbackCache) {
      sendLocationE6(fallbackCache.latE6, fallbackCache.lonE6, forceSend);
    }
    return;
  }

  geolocationInFlight = true;
  navigator.geolocation.getCurrentPosition((pos) => {
    geolocationInFlight = false;
    const latE6 = Math.round(pos.coords.latitude * LOCATION_SCALE);
    const lonE6 = Math.round(pos.coords.longitude * LOCATION_SCALE);
    saveCache(latE6, lonE6);
    sendLocationE6(latE6, lonE6, forceSend);
  }, (err) => {
    geolocationInFlight = false;
    console.log('Location error: ' + err.code + ' ' + err.message);
    if (fallbackCache) {
      sendLocationE6(fallbackCache.latE6, fallbackCache.lonE6, forceSend);
    }
  }, {
    timeout: 15000,
    maximumAge: CACHE_MAX_AGE_MS,
    enableHighAccuracy: false,
  });
}

function handleLocationRequest(forceSend) {
  const cached = loadCache();
  const now = Date.now();

  if (cached && (now - cached.ts) < (forceSend ? REQUEST_DEBOUNCE_MS : CACHE_MAX_AGE_MS)) {
    sendLocationE6(cached.latE6, cached.lonE6, forceSend);
    return;
  }

  fetchFreshLocation(forceSend, cached);
}

Pebble.addEventListener('ready', () => {
  handleLocationRequest(false);
});

Pebble.addEventListener('appmessage', (event) => {
  const payload = event && event.payload;
  if (payload && (payload[MessageKeys.RequestSunData] || payload.RequestSunData)) {
    handleLocationRequest(true);
  }
});
