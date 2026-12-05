import { selectReadingsNode, loadReadings } from './dashboard.js';
import {
  aqiLevel, formatValue, humidityState, lightState, metricInfo, parseMetrics, temperatureState,
} from './sensors.js';
import { icon, iconMarkup, lightIconName, temperatureIconName } from './visuals.js';

const byId = (id) => document.getElementById(id);
const hanoi = [[20.56, 105.27], [21.40, 106.03]];
const reducedMotion = matchMedia('(prefers-reduced-motion: reduce)').matches;
const map = L.map('station-map', { zoomControl: false, zoomSnap: 0.25, zoomAnimation: !reducedMotion,
  fadeAnimation: !reducedMotion, markerZoomAnimation: !reducedMotion }).fitBounds(hanoi);
L.control.zoom({ position: 'bottomright', zoomInTitle: 'Phóng to', zoomOutTitle: 'Thu nhỏ' }).addTo(map);
L.control.scale({ imperial: false }).addTo(map);
const cartography = map.getContainer().closest('.cartography');
const tiles = L.tileLayer('https://tiles.track-asia.com/raster-tiles/v2/{z}/{x}/{y}.png?key=public_key', {
  maxZoom: 17, maxNativeZoom: 16,
  attribution: '&copy; <a href="https://track-asia.com/" target="_blank" rel="noopener">TrackAsia</a> · <a href="https://www.openstreetmap.org/copyright" target="_blank" rel="noopener">OpenStreetMap</a>',
}).addTo(map);
tiles.on('tileerror', () => { byId('tile-error').hidden = false; });
tiles.on('tileload', () => { byId('tile-error').hidden = true; });
map.on('tooltipopen', (event) => {
  cartography.classList.add('tip-open');
  watchTip(event.tooltip);
  placeTip(event.tooltip);
});
map.on('tooltipclose', () => {
  cartography.classList.remove('tip-open');
});
byId('map-reset').onclick = () => map.fitBounds(hanoi, { animate: !reducedMotion });

const entries = new Map();
const date = new Intl.DateTimeFormat('vi-VN', { dateStyle: 'short', timeStyle: 'medium' });
const relative = new Intl.RelativeTimeFormat('vi', { numeric: 'always' });
const coordinates = new Intl.NumberFormat('vi-VN', { maximumFractionDigits: 5 });

function relativeTime(time) {
  const seconds = Math.round((time - Date.now()) / 1000);
  if (seconds > -15) return 'Vừa xong';
  if (seconds > -60) return relative.format(seconds, 'second');
  const minutes = Math.round(seconds / 60);
  if (minutes > -60) return relative.format(minutes, 'minute');
  const hours = Math.round(minutes / 60);
  if (hours > -24) return relative.format(hours, 'hour');
  return date.format(time);
}
const picker = byId('station-select');
let stations = [];
let selected = null;
let loaded = false;
let refreshing = false;

function status(station) {
  if (!station?.lastReceivedAt) return ['waiting', 'Chờ số đo'];
  const age = Date.now() - station.lastReceivedAt;
  return age > 300000 ? ['offline', 'Offline'] : age > 90000 ? ['stale', 'Stale'] : ['live', 'Online'];
}

function title(station) {
  return station.name || station.node_id || 'UART chưa gán trạm';
}

function position(station) {
  if (station.latitude == null || station.longitude == null) return 'Chưa có tọa độ';
  return coordinates.format(station.latitude) + '°, ' + coordinates.format(station.longitude) + '°';
}

function detailLink(node) {
  return '#station=' + encodeURIComponent(node);
}

const readingCache = new Map();

function latestReading(node) {
  const cached = readingCache.get(node);
  if (cached && Date.now() - cached.at < 10000) return cached.promise;
  const promise = fetch('/api/readings?' + new URLSearchParams({ node_id: node }), { signal: AbortSignal.timeout(8000) })
    .then((response) => {
      if (!response.ok) throw new Error('readings');
      return response.json();
    })
    .then(({ readings }) => {
      const values = new Map();
      for (let index = readings.length - 1; index >= 0; index--) {
        for (const line of readings[index].uart.trimEnd().split(/\r?\n/).reverse()) {
          for (const [key, value] of parseMetrics(line)) {
            if (!values.has(key)) values.set(key, value);
          }
        }
      }
      return { values };
    });
  readingCache.set(node, { at: Date.now(), promise });
  promise.catch(() => readingCache.delete(node));
  return promise;
}

function environmentFrom(values) {
  const environment = {};
  for (const [key, value] of values) {
    const { kind } = metricInfo(key);
    if (kind in environment) continue;
    if (kind === 'dust' || kind === 'temperature' || kind === 'humidity' || kind === 'illuminance') {
      environment[kind] = value;
    }
  }
  return environment;
}

const tipWatchers = new WeakMap();

function watchTip(tip) {
  if (tipWatchers.has(tip)) return;
  const observer = new ResizeObserver(() => placeTip(tip));
  observer.observe(tip.getElement());
  tipWatchers.set(tip, observer);
}

function placeTip(tip) {
  const element = tip.getElement();
  if (!element || !tip.isOpen() || typeof tip._source?.getLatLng !== 'function') return;
  const width = element.offsetWidth;
  const height = element.offsetHeight;
  const mapSize = map.getSize();
  const pin = map.latLngToContainerPoint(tip._source.getLatLng());
  const left = pin.x - width / 2;
  const shift = Math.min(Math.max(8, left), Math.max(8, mapSize.x - width - 8)) - left;
  const flip = pin.y - height - 20 < 8 && pin.y + height + 22 <= mapSize.y;
  tip.options.direction = flip ? 'bottom' : 'top';
  tip.options.offset = [shift, flip ? 22 : -20];
  element.style.setProperty('--tip-arrow-x', width / 2 - shift + 'px');
  tip._updatePosition();
}

function readingState(kind, value) {
  if (kind === 'temperature') return temperatureState(value);
  if (kind === 'humidity') return humidityState(value);
  if (kind === 'illuminance') return lightState(value);
  return null;
}

function tipMetricRow(key, value) {
  const info = metricInfo(key);
  const row = document.createElement('div');
  const label = document.createElement('dt');
  const state = readingState(info.kind, value);
  let iconName = null;
  if (info.kind === 'temperature') iconName = temperatureIconName(state);
  else if (info.kind === 'humidity') iconName = 'droplet';
  else if (info.kind === 'illuminance') iconName = lightIconName(state);
  else if (info.kind === 'dust') iconName = 'dust';
  if (iconName) label.append(icon(iconName), info.label);
  else label.textContent = info.label;
  if (state) label.dataset.state = state;
  const reading = document.createElement('dd');
  reading.textContent = value === null ? '—' : formatValue.format(value);
  if (info.unit && value !== null) {
    const unit = document.createElement('small');
    unit.textContent = info.unit;
    reading.append(' ', unit);
  }
  if (info.kind === 'dust' && value !== null) {
    const level = aqiLevel(value);
    if (level) {
      const health = document.createElement('span');
      health.className = 'tip-health';
      health.dataset.level = level.key;
      health.textContent = level.label;
      reading.append(' ', health);
    }
  }
  row.append(label, reading);
  return row;
}

async function fillTip(node, body, tip) {
  try {
    const { values } = await latestReading(node);
    if (!body.isConnected) return;
    if (!values.size) {
      body.replaceChildren(tipNote('Chưa có số đo cho trạm này.'));
      placeTip(tip);
      return;
    }
    const list = document.createElement('dl');
    list.className = 'tip-metrics';
    for (const [key, value] of values) list.append(tipMetricRow(key, value));
    body.replaceChildren(list);
    placeTip(tip);
  } catch {
    if (body.isConnected) {
      body.replaceChildren(tipNote('Không tải được số đo.'));
      placeTip(tip);
    }
  }
}

function tipNote(text) {
  const paragraph = document.createElement('p');
  paragraph.className = 'tip-note';
  paragraph.textContent = text;
  return paragraph;
}

function tooltip(station, tip) {
  const content = document.createElement('div');
  const head = document.createElement('div');
  head.className = 'tip-head';
  const heading = document.createElement('strong');
  heading.textContent = title(station);
  const [kind, label] = status(station);
  const state = document.createElement('span');
  state.className = 'status';
  state.dataset.state = kind;
  state.textContent = label;
  head.append(heading, state);
  const body = document.createElement('div');
  body.className = 'tip-body';
  body.append(tipNote(station.node_id ? 'Đang tải số đo…' : 'Trạm chưa được gán mã node.'));
  const foot = document.createElement('p');
  foot.className = 'tip-foot';
  foot.textContent = 'Chọn trạm trong danh sách rồi kéo xuống xem chi tiết.';
  content.append(head, body, foot);
  if (station.node_id) fillTip(station.node_id, body, tip);
  return content;
}

function pinMarkup(environment) {
  const temperature = temperatureState(environment?.temperature);
  const humidity = humidityState(environment?.humidity);
  const light = lightState(environment?.illuminance);
  const temperatureGlyph = temperature ? iconMarkup(temperatureIconName(temperature)) : '';
  const humidityBadge = humidity
    ? `<span class="pin-badge pin-badge--humidity" data-state="${humidity}">${iconMarkup('droplet')}</span>`
    : '';
  const lightBadge = light
    ? `<span class="pin-badge pin-badge--light" data-state="${light}">${iconMarkup(lightIconName(light))}</span>`
    : '';
  return `<span class="pin-core"><span class="pin-env">${temperatureGlyph}</span><span class="pin-badges">${humidityBadge}${lightBadge}</span></span>`;
}

function markerLabel(station, stateLabel, environment, level) {
  const parts = [title(station), stateLabel];
  if (level) parts.push('bụi mịn ' + level.label.toLowerCase());
  if (Number.isFinite(environment?.temperature)) parts.push(formatValue.format(environment.temperature) + ' °C');
  if (Number.isFinite(environment?.humidity)) parts.push(formatValue.format(environment.humidity) + '%');
  if (Number.isFinite(environment?.illuminance)) parts.push(formatValue.format(environment.illuminance) + ' lx');
  return parts.join(' · ');
}

function applyMarker(entry) {
  const element = entry.marker?.getElement();
  if (!element) return;
  const [kind, label] = status(entry.station);
  const environment = kind === 'live' ? entry.env : null;
  const level = aqiLevel(environment?.dust);
  const signature = [kind, environment?.dust, environment?.temperature, environment?.humidity, environment?.illuminance].join('|');
  if (entry.markerElement !== element || entry.markerSignature !== signature) {
    element.innerHTML = pinMarkup(environment);
    element.dataset.state = kind;
    if (level) element.dataset.level = level.key;
    else delete element.dataset.level;
    entry.markerElement = element;
    entry.markerSignature = signature;
  }
  element.setAttribute('aria-label', markerLabel(entry.station, label, environment, level));
}

function loadEnvironment(entry) {
  const node = entry.station?.node_id;
  if (!node || !entry.marker) return;
  const version = ++entry.envVersion;
  latestReading(node).then(({ values }) => {
    if (version !== entry.envVersion) return;
    entry.env = environmentFrom(values);
    applyMarker(entry);
  }).catch(() => { /* Keep the last known environment reading. */ });
}

function renderDirectory() {
  for (const station of stations) {
    const key = station.node_id;
    if (!key) continue;
    let entry = entries.get(key);
    if (!entry) {
      const row = document.createElement('li');
      const link = document.createElement('a');
      link.href = detailLink(key);
      const name = document.createElement('strong');
      const state = document.createElement('span');
      state.className = 'status';
      const meta = document.createElement('small');
      const time = document.createElement('small');
      time.className = 'row-time';
      link.append(name, state, meta, time);
      row.append(link);
      if (key) byId('station-list').append(row);
      let option = null;
      if (key) {
        option = new Option(title(station), key);
        picker.add(option);
      }
      entry = { row, link, name, state, meta, time, option, marker: null, env: null, envVersion: 0, markerSignature: '' };
      entries.set(key, entry);
    }
    entry.station = station;
    entry.name.textContent = title(station);
    if (entry.option) entry.option.textContent = title(station);
    entry.meta.textContent = station.latitude == null ? position(station) : station.note || position(station);
    entry.time.textContent = station.lastReceivedAt ? relativeTime(station.lastReceivedAt) : 'Chưa nhận số đo';
    if (station.latitude == null || station.longitude == null) continue;
    const point = [station.latitude, station.longitude];
    if (!entry.marker) {
      entry.marker = L.marker(point, { icon: L.divIcon({
        className: 'map-pin', html: pinMarkup(null), iconSize: [44, 44], iconAnchor: [22, 22],
      }) }).addTo(map);
      entry.marker.bindTooltip(function () { return tooltip(entry.station, this); }, {
        direction: 'top', offset: [0, -20], opacity: 1, className: 'station-tip',
      });
    } else if (!entry.marker.getLatLng().equals(point)) {
      entry.marker.setLatLng(point);
    }
    applyMarker(entry);
    loadEnvironment(entry);
  }
  const namedCount = stations.filter((station) => station.node_id).length;
  byId('station-count').textContent = namedCount + ' trạm';
  byId('empty-stations').hidden = namedCount > 0;
  byId('empty-stations').textContent = 'Chưa có trạm. Chạy file mô phỏng hoặc kết nối một thiết bị.';
  picker.disabled = namedCount === 0;
}

function renderStatus() {
  let live = 0;
  for (const entry of entries.values()) {
    const [kind, label] = status(entry.station);
    if (kind === 'live' && entry.station.node_id) live++;
    if (entry.state.dataset.state !== kind) {
      entry.state.dataset.state = kind;
      entry.state.textContent = label;
    }
    if (entry.marker) applyMarker(entry);
    const time = entry.station.lastReceivedAt ? relativeTime(entry.station.lastReceivedAt) : 'Chưa nhận số đo';
    if (entry.time.textContent !== time) entry.time.textContent = time;
  }
  if (loaded) byId('network-status').textContent = live + ' / ' + stations.filter((station) => station.node_id).length + ' trạm đang gửi';
  const station = selectedStation();
  const [kind, label] = status(station);
  byId('station-state').dataset.state = kind;
  byId('station-state').textContent = label;
  byId('last-update').textContent = station?.lastReceivedAt ? date.format(station.lastReceivedAt) : '—';
}

function defaultNode() {
  return stations.find((station) => station.node_id)?.node_id ?? null;
}

function selectedStation() {
  return entries.get(selected)?.station ?? null;
}

function renderRoute() {
  const fragment = location.hash.slice(1);
  const onDetail = fragment.startsWith('station=') || fragment === 'stations' || fragment === 'station-panel';
  let target = null;
  if (fragment.startsWith('station=')) {
    try { target = decodeURIComponent(fragment.slice(8)); } catch { target = null; }
    if (!entries.has(target)) target = defaultNode();
  } else if (!entries.has(selected)) {
    target = defaultNode();
  } else {
    target = selected;
  }
  selected = target;

  const station = selectedStation();
  picker.value = selected ?? '';
  byId('detail-title').textContent = station ? title(station) : 'Thông số trạm';
  byId('station-note').textContent = station?.note || '';
  byId('station-position').textContent = station ? position(station) : 'Chưa có trạm';

  for (const [key, entry] of entries) {
    if (key && key === selected) entry.link.setAttribute('aria-current', 'true');
    else entry.link.removeAttribute('aria-current');
  }

  document.title = (onDetail && station ? title(station) : 'Bản đồ Hà Nội') + ' · Trạm quan trắc';
  selectReadingsNode(selected);
  renderStatus();
}

function showError() {
  byId('api-error').textContent = 'Mất kết nối dữ liệu. Dashboard sẽ tự thử lại sau 10 giây.';
  byId('api-error').hidden = false;
}

async function refresh() {
  if (document.hidden || refreshing) return;
  refreshing = true;
  try {
    const response = await fetch('/api/stations', { signal: AbortSignal.timeout(8000) });
    if (!response.ok) throw new Error('stations');
    stations = (await response.json()).stations;
    loaded = true;
    renderDirectory();
    renderRoute();
    if (selected) await loadReadings();
    byId('api-error').hidden = true;
  } catch { showError(); }
  finally { refreshing = false; }
}

picker.onchange = () => { location.hash = detailLink(picker.value); };
window.addEventListener('hashchange', () => {
  renderRoute();
  if (selected) loadReadings().catch(showError);
});
document.addEventListener('visibilitychange', () => { if (!document.hidden) refresh(); });

renderRoute();
refresh();
async function startUpdates() {
  let config;
  try {
    const response = await fetch('/api/runtime', {signal: AbortSignal.timeout(8000)});
    if (!response.ok) throw new Error('runtime');
    config = await response.json();
  } catch {
    showError();
    setTimeout(startUpdates, 10000);
    return;
  }
  if (config.transport === 'polling') {
    setInterval(() => { readingCache.clear(); refresh(); }, config.pollIntervalMs || 10000);
    return;
  }
  const stream = new EventSource('/api/stream');
  stream.addEventListener('update', () => { readingCache.clear(); refresh(); });
  stream.addEventListener('unavailable', showError);
  stream.onerror = showError;
  stream.onopen = () => { readingCache.clear(); refresh(); };
}
startUpdates();
byId('remote-config').onsubmit = async event => {
  event.preventDefault();
  if (!selected) return;
  const period_ms = Number(new FormData(event.target).get('period')) * 1000;
  try {
    const response = await fetch('/api/stations/' + encodeURIComponent(selected) + '/config', {
      method: 'PUT', headers: {'Content-Type': 'application/json'}, body: JSON.stringify({period_ms})});
    if (!response.ok) throw new Error('config');
    byId('config-result').textContent = 'Đã lưu. Chờ trạm thức và xác nhận áp dụng.';
  } catch { byId('config-result').textContent = 'Không lưu được cấu hình. Kiểm tra kết nối và thử lại.'; }
};
setInterval(renderStatus, 1000);
