const MessageKeys = require('message_keys');

// Set to true only for emulator testing; default false so device GPS is used.
const FORCE_SHANGHAI_LOCATION = false;
const SHANGHAI_COORDS = Object.freeze({
  latitude: 31.2304,
  longitude: 121.4737,
});

const LOCATION_SCALE = 1000000;

function sendLocation(lat, lon) {
  const payload = {};
  payload[MessageKeys.LatitudeE6] = Math.round(lat * LOCATION_SCALE);
  payload[MessageKeys.LongitudeE6] = Math.round(lon * LOCATION_SCALE);

  Pebble.sendAppMessage(payload, () => {
    console.log(`Sent location lat=${lat}, lon=${lon}`);
  }, (err) => {
    console.log(`Location send failed: ${err && err.error ? err.error.message : 'unknown'}`);
  });
}

function handleLocationSuccess(pos) {
  sendLocation(pos.coords.latitude, pos.coords.longitude);
}

function handleLocationError(err) {
  console.log(`Location error: ${err.code} ${err.message}`);
}

function requestLocation() {
  if(FORCE_SHANGHAI_LOCATION) {
    console.log('Using Shanghai coordinates for emulator testing (remove before release)');
    sendLocation(SHANGHAI_COORDS.latitude, SHANGHAI_COORDS.longitude);
    return;
  }

  if(!navigator || !navigator.geolocation) {
    console.log('Geolocation unavailable');
    return;
  }

  navigator.geolocation.getCurrentPosition(handleLocationSuccess, handleLocationError, {
    timeout: 15000,
    maximumAge: 60 * 60 * 1000,
    enableHighAccuracy: false,
  });
}

Pebble.addEventListener('ready', () => {
  console.log('JS ready, requesting location');
  requestLocation();
});

Pebble.addEventListener('appmessage', (event) => {
  if(event && event.payload && event.payload[MessageKeys.RequestSunData]) {
    requestLocation();
  }
});
