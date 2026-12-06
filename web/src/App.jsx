import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { aqiLevel, formatValue, humidityState, lightState, metricInfo, temperatureState } from './sensors.js';

const date = new Intl.DateTimeFormat('vi-VN', { dateStyle: 'short', timeStyle: 'medium' });
const views = [['value', 'Giá trị'], ['trend', 'Biểu đồ đường'], ['meter', 'Thanh mức'], ['bars', 'Biểu đồ cột']];
const kindOrder = { dust: 0, temperature: 1, humidity: 2, illuminance: 3, voltage: 4, current: 5, power: 6 };

async function api(path, options = {}) {
  const response = await fetch(path, { credentials: 'same-origin', ...options });
  if (response.status === 401) throw new Error('unauthorized');
  if (!response.ok) throw new Error('request_failed');
  return response.status === 204 ? null : response.json();
}

function stationStatus(station, now) {
  if (!station?.lastReceivedAt) return ['waiting', 'Chờ số đo'];
  const age = now - station.lastReceivedAt;
  return age > 300000 ? ['offline', 'Offline'] : age > 90000 ? ['stale', 'Stale'] : ['live', 'Online'];
}

function stationTitle(station) { return station.name || station.node_id; }
function position(station) {
  return station?.latitude == null || station?.longitude == null
    ? 'Chưa có tọa độ' : `${station.latitude.toFixed(5)}°, ${station.longitude.toFixed(5)}°`;
}

function Status({ station, now }) {
  const [kind, label] = stationStatus(station, now);
  return <span className="status" data-state={kind}>{label}</span>;
}

function Login({ onLogin }) {
  const [username, setUsername] = useState('');
  const [password, setPassword] = useState('');
  const [message, setMessage] = useState('');
  const [busy, setBusy] = useState(false);

  async function submit(event) {
    event.preventDefault();
    setBusy(true);
    setMessage('');
    try {
      const user = await api('/api/login', {
        method: 'POST', headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ username, password }),
      });
      setPassword('');
      onLogin(user);
    } catch (error) {
      setMessage(error.message === 'unauthorized' ? 'Tên đăng nhập hoặc mật khẩu chưa đúng.' : 'Chưa đăng nhập được. Vui lòng thử lại sau.');
    } finally { setBusy(false); }
  }

  return <main className="login-page">
    <div className="login-shell">
      <section className="login-story" aria-labelledby="login-title">
        <div className="login-brand"><span className="login-emblem" aria-hidden="true">◎</span><span>WEATHERNET <span className="login-brand-light">/ HÀ NỘI</span></span></div>
        <div className="login-copy"><span className="eyebrow">Mạng quan trắc thời gian thực</span>
          <h1 id="login-title">Một góc nhìn rõ hơn về <em>môi trường quanh ta.</em></h1>
          <p>Theo dõi các trạm, xem số đo mới nhất và quản lý thông tin trạm trong một không gian chung.</p>
        </div>
        <div className="login-art" aria-hidden="true"><div className="orbit orbit-one"/><div className="orbit orbit-two"/><div className="orbit orbit-three"/><span className="art-center">HÀ NỘI<br/><b>21°N · 105°E</b></span><span className="art-point point-a"/><span className="art-point point-b"/><span className="art-point point-c"/></div>
        <div className="login-footer"><span>TRẠM QUAN TRẮC</span><span>01 / DỮ LIỆU TRỰC TIẾP</span></div>
      </section>
      <section className="login-panel" aria-labelledby="sign-in-title">
        <div className="login-panel-inner"><span className="eyebrow">Chào mừng trở lại</span>
          <h2 id="sign-in-title">Đăng nhập</h2>
          <p className="login-intro">Dùng tài khoản được cấp để truy cập bảng điều khiển.</p>
          <form onSubmit={submit} className="login-form">
            <label>Tên đăng nhập<input name="username" autoComplete="username" value={username} onChange={event => setUsername(event.target.value)} required autoFocus /></label>
            <label>Mật khẩu<input name="password" type="password" autoComplete="current-password" value={password} onChange={event => setPassword(event.target.value)} required /></label>
            <button type="submit" disabled={busy}>{busy ? 'Đang đăng nhập…' : 'Vào bảng điều khiển'} <span aria-hidden="true">→</span></button>
            {message && <p className="login-error" role="alert">{message}</p>}
          </form>
          <p className="login-help">Tài khoản quản lý xem và sửa mọi trạm. Tài khoản cấu hình chỉ quản lý trạm được cấp quyền; tài khoản xem chỉ truy cập số đo.</p>
        </div>
      </section>
    </div>
  </main>;
}

function MapPanel({ stations, onSelect, now }) {
  const container = useRef(null);
  const map = useRef(null);
  const markers = useRef([]);
  const [tileError, setTileError] = useState(false);
  useEffect(() => {
    const L = window.L;
    if (!L || !container.current) return;
    const instance = L.map(container.current, { zoomControl: false, zoomSnap: 0.25 }).fitBounds([[20.56, 105.27], [21.40, 106.03]]);
    L.control.zoom({ position: 'bottomright' }).addTo(instance);
    L.control.scale({ imperial: false }).addTo(instance);
    const tiles = L.tileLayer('https://tiles.track-asia.com/raster-tiles/v2/{z}/{x}/{y}.png?key=public_key', {
      maxZoom: 17, maxNativeZoom: 16,
      attribution: '&copy; <a href="https://track-asia.com/" target="_blank" rel="noopener">TrackAsia</a> · <a href="https://www.openstreetmap.org/copyright" target="_blank" rel="noopener">OpenStreetMap</a>',
    }).addTo(instance);
    tiles.on('tileerror', () => setTileError(true));
    tiles.on('tileload', () => setTileError(false));
    map.current = instance;
    return () => { instance.remove(); map.current = null; markers.current = []; };
  }, []);
  useEffect(() => {
    const L = window.L;
    if (!map.current || !L) return;
    markers.current.forEach(marker => marker.remove());
    markers.current = stations.filter(station => station.latitude != null && station.longitude != null).map(station => {
      const [kind, label] = stationStatus(station, now);
      const marker = L.marker([station.latitude, station.longitude], {
        icon: L.divIcon({ className: 'map-pin', html: `<span class="pin-core"></span>`, iconSize: [44, 44], iconAnchor: [22, 22] }),
      }).addTo(map.current);
      marker.getElement().dataset.state = kind;
      const tooltip = document.createElement('div');
      const heading = document.createElement('strong');
      heading.textContent = stationTitle(station);
      const detail = document.createElement('p');
      detail.textContent = `${label} · ${position(station)}`;
      tooltip.append(heading, detail);
      marker.bindTooltip(tooltip, { direction: 'top', offset: [0, -20], className: 'station-tip' });
      marker.on('click', () => onSelect(station.node_id, true));
      return marker;
    });
  }, [stations, now, onSelect]);
  return <section className="cartography" aria-label="Vị trí trạm quan trắc">
    <div id="station-map" ref={container} aria-label="Bản đồ các trạm khu vực Hà Nội" />
    <button id="map-reset" type="button" onClick={() => map.current?.fitBounds([[20.56, 105.27], [21.40, 106.03]])}>Toàn Hà Nội</button>
    {tileError && <p className="tile-notice" role="status">Chưa tải được bản đồ nền. Bạn vẫn có thể chọn trạm trong danh sách.</p>}
    <ul className="map-legend"><li><span className="legend-dot" data-level="good"/>Đang gửi</li><li><span className="legend-dot" data-level="none"/>Chưa có số đo / cũ</li></ul>
  </section>;
}

function Trend({ points, bars }) {
  const element = useRef(null);
  useEffect(() => {
    if (!element.current || !window.echarts) return;
    const chart = window.echarts.init(element.current);
    chart.setOption({ animation: false, grid: { left: 45, right: 12, top: 12, bottom: 24 },
      tooltip: { trigger: 'axis' }, xAxis: { type: 'time' }, yAxis: { type: 'value', scale: true },
      series: [{ type: bars ? 'bar' : 'line', showSymbol: false, data: points.map(point => [point.time, point.value]), itemStyle: { color: '#216e53' } }] });
    const observer = new ResizeObserver(() => chart.resize());
    observer.observe(element.current);
    return () => { observer.disconnect(); chart.dispose(); };
  }, [points, bars]);
  return <div className="trend" ref={element} role="img" aria-label={`Biểu đồ ${points.length} số đo`} style={{ height: 180 }} />;
}

function MetricCard({ metric }) {
  const { key, latest, history } = metric;
  const info = metricInfo(key);
  const preference = `weather:view:${key}`;
  const [view, setView] = useState(() => {
    try { return localStorage.getItem(preference) || info.view; } catch { return info.view; }
  });
  const value = latest?.value ?? null;
  const level = info.kind === 'dust' ? aqiLevel(value) : null;
  const state = info.kind === 'temperature' ? temperatureState(value) : info.kind === 'humidity' ? humidityState(value) : info.kind === 'illuminance' ? lightState(value) : null;
  return <article className="metric" data-kind={info.kind} data-state={state || undefined} data-level={level?.key || 'none'}>
    <div className="metric-head"><h3>{info.label}</h3><label className="view-picker"><span className="sr-only">Kiểu hiển thị {info.label}</span><select value={view} onChange={event => { setView(event.target.value); try { localStorage.setItem(preference, event.target.value); } catch { /* Optional. */ } }}>{views.map(([value, label]) => <option key={value} value={value}>{label}</option>)}</select></label></div>
    <p className="reading">{value == null ? '—' : formatValue.format(value)}{value != null && info.unit && <small>{info.unit}</small>}</p>
    {(view === 'trend' || view === 'bars') && history.length > 0 ? <Trend points={history} bars={view === 'bars'} /> :
      view === 'meter' && value != null ? <meter className="meter" min="0" max="100" value={Math.max(0, Math.min(100, value))} aria-label={`${info.label} trên thang 0 đến 100`} /> :
      <p className="reading-meta">{latest ? date.format(latest.time) : 'Chưa có giá trị đo'}</p>}
    {level && <p className="metric-health">{level.label}</p>}
  </article>;
}

function metricsFrom(readings) {
  const cutoff = Date.now() - 86400000;
  const result = new Map();
  for (const batch of [...readings].sort((a, b) => a.receivedAt - b.receivedAt)) {
    if (batch.receivedAt < cutoff) continue;
    for (const [key, value] of Object.entries(batch.payload?.data || {})) {
      if (!result.has(key) && result.size >= 24) continue;
      const metric = result.get(key) || { key, latest: null, history: [] };
      metric.latest = { value, time: batch.receivedAt };
      if (value != null) metric.history.push({ value, time: batch.receivedAt });
      result.set(key, metric);
    }
  }
  return [...result.values()].map(metric => ({ ...metric, history: metric.history.slice(-5000) }))
    .sort((a, b) => (kindOrder[metricInfo(a.key).kind] ?? 99) - (kindOrder[metricInfo(b.key).kind] ?? 99));
}

function ConfigForm({ station }) {
  const [period, setPeriod] = useState(30);
  const [ntp, setNtp] = useState('');
  const [ssid, setSsid] = useState('');
  const [password, setPassword] = useState('');
  const [message, setMessage] = useState('');
  useEffect(() => { setPeriod((station.period_ms || 5000) / 1000); setMessage(''); }, [station.node_id, station.period_ms]);
  async function submit(event) {
    event.preventDefault();
    try {
      const body = { period_ms: Number(period) * 1000 };
      if (ntp.trim()) body.ntp_server = ntp.trim();
      if (ssid.trim()) { body.wifi_ssid = ssid.trim(); body.wifi_password = password; }
      await api(`/api/stations/${encodeURIComponent(station.node_id)}/config`, { method: 'PUT', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
      setPassword('');
      setMessage('Đã gửi yêu cầu. Chờ thiết bị báo kết quả áp dụng.');
    } catch { setMessage('Không lưu được cấu hình. Vui lòng thử lại.'); }
  }
  return <form id="remote-config" className="admin-form" onSubmit={submit}><h3>Cấu hình từ xa</h3>
    <label>Chu kỳ đo (giây)<input type="number" min="1" max="300" value={period} onChange={event => setPeriod(event.target.value)} required /></label>
    <label>Máy chủ NTP mới (để trống nếu giữ nguyên)<input value={ntp} onChange={event => setNtp(event.target.value)} maxLength="120" /></label>
    <label>Wi-Fi SSID mới (để trống nếu giữ nguyên)<input value={ssid} onChange={event => setSsid(event.target.value)} maxLength="32" /></label>
    {ssid && <label>Mật khẩu Wi-Fi mới<input type="password" value={password} onChange={event => setPassword(event.target.value)} maxLength="63" autoComplete="new-password" /></label>}
    <button type="submit">Gửi cấu hình</button><p role="status">{message}</p>
    <small>Trạng thái: {station.reported?.version === station.version ? station.reported?.status || 'đã phản hồi' : 'đang chờ thiết bị'}. Wi-Fi mới sẽ tự quay về mạng cũ nếu kết nối thất bại.</small>
  </form>;
}

function ConfigOnly({ user, onLogout, onExpired }) {
  const [station, setStation] = useState(null);
  const [error, setError] = useState('');
  async function refresh() {
    try {
      const data = await api('/api/stations');
      setStation(data.stations[0] || null);
      setError('');
    } catch (reason) { if (reason.message === 'unauthorized') onExpired(); else setError('Chưa tải được trạm. Đang thử lại…'); }
  }
  useEffect(() => { refresh(); const timer = setInterval(refresh, 10000); return () => clearInterval(timer); }, []);
  return <main className="config-page"><header className="config-header"><span className="eyebrow">WEATHERNET / CẤU HÌNH</span><button type="button" onClick={onLogout}>Đăng xuất</button></header>
    <div className="config-intro"><h1>Cấu hình trạm</h1><p>Tài khoản {user.username} chỉ quản lý trạm được cấp quyền.</p></div>
    {error && <p className="notice" role="status">{error}</p>}
    {station ? <><div className="config-identity"><strong>{station.name || station.node_id}</strong><span>ID {station.node_id}</span></div><div className="admin-grid"><ConfigForm station={station}/><MetadataForm station={station} onSaved={refresh}/></div><OtaForm station={station}/></> : <p>Chưa có trạm được gán.</p>}
  </main>;
}

function OtaForm({ station }) {
  const [file, setFile] = useState(null);
  const [message, setMessage] = useState('');
  const [busy, setBusy] = useState(false);
  async function submit(event) {
    event.preventDefault();
    if (!file) return;
    setBusy(true);
    try {
      await api(`/api/stations/${encodeURIComponent(station.node_id)}/firmware`, {
        method: 'POST', headers: { 'Content-Type': 'application/octet-stream' }, body: file,
      });
      setMessage('Đã gửi lệnh OTA. Theo dõi trạng thái thiết bị trước khi coi là hoàn tất.');
    } catch { setMessage('Không gửi được OTA. Cần truy cập qua HTTPS và chọn firmware ESP32-C3 hợp lệ.'); }
    finally { setBusy(false); }
  }
  return <form className="admin-form ota-form" onSubmit={submit}><h3>Cập nhật ESP32-C3 qua OTA</h3>
    <label>Firmware .bin<input type="file" accept=".bin,application/octet-stream" onChange={event => setFile(event.target.files?.[0] || null)} required /></label>
    <button type="submit" disabled={busy}>{busy ? 'Đang tải lên…' : 'Gửi firmware'}</button><p role="status">{message}</p>
    <small>Cần nạp bản firmware hỗ trợ OTA và bảng phân vùng mới bằng USB một lần.</small>
  </form>;
}

function MetadataForm({ station, onSaved }) {
  const [form, setForm] = useState({ name: '', latitude: '', longitude: '', note: '' });
  const [message, setMessage] = useState('');
  useEffect(() => { setForm({ name: station.name || '', latitude: station.latitude ?? '', longitude: station.longitude ?? '', note: station.note || '' }); setMessage(''); }, [station.node_id, station.name, station.latitude, station.longitude, station.note]);
  const change = event => setForm(current => ({ ...current, [event.target.name]: event.target.value }));
  async function submit(event) {
    event.preventDefault();
    try {
      await api(`/api/stations/${encodeURIComponent(station.node_id)}/metadata`, { method: 'PUT', headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ ...form, latitude: Number(form.latitude), longitude: Number(form.longitude) }) });
      setMessage('Đã lưu thông tin trạm.');
      onSaved();
    } catch { setMessage('Không lưu được thông tin trạm. Kiểm tra các trường và thử lại.'); }
  }
  return <form className="admin-form metadata-form" onSubmit={submit}><h3>Thông tin trạm</h3>
    <label>Tên trạm<input name="name" value={form.name} onChange={change} required maxLength="120" /></label>
    <label>Vĩ độ<input name="latitude" type="number" step="any" min="-90" max="90" value={form.latitude} onChange={change} required /></label>
    <label>Kinh độ<input name="longitude" type="number" step="any" min="-180" max="180" value={form.longitude} onChange={change} required /></label>
    <label>Ghi chú<input name="note" value={form.note} onChange={change} maxLength="500" /></label>
    <button type="submit">Lưu thông tin trạm</button><p role="status">{message}</p>
  </form>;
}

function Dashboard({ user, onLogout, onExpired }) {
  const [stations, setStations] = useState([]);
  const [selected, setSelected] = useState(null);
  const [readings, setReadings] = useState([]);
  const [error, setError] = useState('');
  const [now, setNow] = useState(Date.now());
  const selectedRef = useRef(selected);
  selectedRef.current = selected;

  async function refresh() {
    if (document.hidden) return;
    try {
      const rows = await api('/api/stations', { signal: AbortSignal.timeout(8000) });
      setStations(rows.stations);
      setError('');
    } catch (reason) { if (reason.message === 'unauthorized') onExpired(); else setError('Mất kết nối dữ liệu. Đang thử lại…'); }
  }
  useEffect(() => { refresh(); const timer = setInterval(refresh, 10000); return () => clearInterval(timer); }, []);
  useEffect(() => { const timer = setInterval(() => setNow(Date.now()), 10000); return () => clearInterval(timer); }, []);
  useEffect(() => {
    if (!stations.length) return;
    const hash = window.location.hash;
    let wanted = null;
    if (hash.startsWith('#station=')) {
      try { wanted = decodeURIComponent(hash.slice(9)); } catch { /* Ignore malformed links. */ }
    }
    if (wanted && stations.some(station => station.node_id === wanted)) setSelected(wanted);
    else if (!stations.some(station => station.node_id === selectedRef.current)) setSelected(stations[0].node_id);
  }, [stations]);
  useEffect(() => {
    if (!selected) return;
    let active = true;
    async function load() {
      if (document.hidden) return;
      try {
        const data = await api('/api/readings?' + new URLSearchParams({ node_id: selected }), { signal: AbortSignal.timeout(8000) });
        if (active) setReadings(data.readings);
      } catch (reason) { if (reason.message === 'unauthorized') onExpired(); else if (active) setError('Không tải được số đo. Đang thử lại…'); }
    }
    setReadings([]);
    load();
    const timer = setInterval(load, 10000);
    return () => { active = false; clearInterval(timer); };
  }, [selected]);

  const choose = useCallback((node, scroll = false) => {
    setSelected(node);
    window.history.replaceState(null, '', '#station=' + encodeURIComponent(node));
    if (scroll) document.getElementById('station-panel')?.scrollIntoView({ behavior: 'smooth' });
  }, []);
  const station = stations.find(row => row.node_id === selected);
  const metrics = useMemo(() => metricsFrom(readings), [readings]);
  const live = stations.filter(row => stationStatus(row, now)[0] === 'live').length;

  return <>
    <a className="skip" href="#content">Đến nội dung</a>
    <header className="masthead"><div className="mast-inner"><a className="brand" href="#map-heading"><span className="brand-mark" aria-hidden="true">◎</span><span className="brand-text"><span className="brand-name">Trạm quan trắc</span><span className="brand-city">Hà Nội</span></span></a>
      <div className="account"><span>{user.username} · {user.role === 'admin' ? 'Quản lý' : 'Chỉ xem'}</span><button type="button" onClick={onLogout}>Đăng xuất</button></div></div></header>
    <main className="layout" id="content"><p className="notice" role="status" hidden={!error}>{error}</p>
      <section id="map-panel" aria-labelledby="map-heading"><div className="overview"><div className="overview-lead"><h1 id="map-heading">Mạng trạm<br/>Hà Nội</h1><p className="lede">Bản tin từ các điểm quan trắc quanh thành phố, cập nhật khi thiết bị gửi dữ liệu mới.</p></div><div className="telemetry"><p id="network-status">{live} / {stations.length} trạm đang gửi</p><p className="telemetry-note">Hiển thị 24 giờ gần nhất</p></div></div>
        <div className="atlas"><MapPanel stations={stations} onSelect={choose} now={now} /><aside className="directory"><div className="directory-head"><h2>Danh sách trạm</h2><span id="station-count">{stations.length} trạm</span></div><ul id="station-list">{stations.map(row => <li key={row.node_id}><a href={'#station=' + encodeURIComponent(row.node_id)} aria-current={selected === row.node_id ? 'true' : undefined} onClick={event => { event.preventDefault(); choose(row.node_id, true); }}><strong>{stationTitle(row)}</strong><Status station={row} now={now}/><small>{row.note || position(row)}</small><small className="row-time">{row.lastReceivedAt ? date.format(row.lastReceivedAt) : 'Chưa nhận số đo'}</small></a></li>)}</ul>{stations.length === 0 && <p className="muted">Chưa có trạm nào.</p>}<p className="directory-foot">Chọn một trạm rồi kéo xuống để xem các chỉ số cảm biến.</p></aside></div></section>
      <section id="station-panel" aria-labelledby="detail-title"><div className="overview overview-detail"><div className="overview-lead"><h2 id="detail-title">{station ? stationTitle(station) : 'Thông số trạm'}</h2><p className="lede">{station?.note || ''}</p></div><div className="detail-tools"><label className="selector">Chọn trạm <select id="station-select" value={selected || ''} onChange={event => choose(event.target.value)}>{stations.map(row => <option key={row.node_id} value={row.node_id}>{stationTitle(row)}</option>)}</select></label><dl className="last-update"><dt>Lần nhận gần nhất</dt><dd>{station?.lastReceivedAt ? date.format(station.lastReceivedAt) : '—'}</dd></dl></div></div>
        <div className="station-summary"><div className="summary-main"><Status station={station} now={now}/><p className="coordinates">{position(station)}</p></div><p className="summary-hint">Online: dưới 90 giây; Stale: đến 5 phút; Offline: quá 5 phút.</p></div>
        {station && user.role === 'admin' && <><div className="admin-grid"><ConfigForm station={station}/><MetadataForm station={station} onSaved={refresh}/></div><OtaForm station={station}/></>}
        <section className="measurements" aria-labelledby="measurements-title"><div className="section-heading"><h2 id="measurements-title">Chỉ số cảm biến</h2><span>{metrics.length ? `${metrics.length} chỉ số` : ''}</span></div>{metrics.length ? <div className="metric-grid">{metrics.map(metric => <MetricCard key={metric.key} metric={metric}/>)}</div> : <p className="empty">Chưa có số đo cho trạm này. Bản tin sẽ xuất hiện sau lần gửi kế tiếp.</p>}</section>
      </section>
    </main>
  </>;
}

export default function App() {
  const [user, setUser] = useState(undefined);
  useEffect(() => { api('/api/session').then(setUser).catch(() => setUser(null)); }, []);
  async function logout() { try { await api('/api/logout', { method: 'POST' }); } finally { setUser(null); } }
  if (user === undefined) return <div className="app-loading">Đang mở bảng điều khiển…</div>;
  return user ? user.role === 'config' ? <ConfigOnly user={user} onLogout={logout} onExpired={() => setUser(null)}/> : <Dashboard user={user} onLogout={logout} onExpired={() => setUser(null)}/> : <Login onLogin={setUser}/>;
}
