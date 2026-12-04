import { formatValue, metricInfo, parseMetrics } from './sensors.js';

const grid = document.querySelector('#metric-grid');
const raw = document.querySelector('#raw');
const connection = document.querySelector('#connection');
const dateFormat = new Intl.DateTimeFormat('vi-VN', { dateStyle: 'short', timeStyle: 'medium' });
const metrics = new Map();
const rawLines = [];
const views = [['value', 'Giá trị'], ['trend', 'Biểu đồ đường'], ['meter', 'Thanh mức'], ['bars', 'Biểu đồ cột']];
const charts = new ResizeObserver((entries) => {
  for (const { target } of entries) {
    const { history, picker } = metrics.get(target.dataset.metric);
    drawTrend(target, history, picker.value === 'bars');
  }
});
let cursor;
let lastReceived;
let reachable = null;

function element(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function refreshStatus() {
  const [state, label] = reachable === false ? ['error', 'Mất kết nối web']
    : lastReceived ? (Date.now() - lastReceived > 30000 ? ['stale', 'Dữ liệu cũ'] : ['live', 'Đang nhận dữ liệu'])
      : ['waiting', reachable ? 'Chờ bản tin UART' : 'Đang kết nối'];
  if (connection.dataset.state !== state || connection.lastChild.textContent !== label) {
    connection.dataset.state = state;
    connection.replaceChildren(element('span'), document.createTextNode(label));
  }
  document.querySelector('#last-update').textContent = lastReceived ? dateFormat.format(lastReceived) : '—';
}

function drawTrend(canvas, history, bars) {
  const width = canvas.clientWidth;
  const height = canvas.clientHeight;
  if (!width || !height) return;
  const scale = window.devicePixelRatio || 1;
  canvas.width = width * scale;
  canvas.height = height * scale;
  const context = canvas.getContext('2d');
  context.scale(scale, scale);
  context.strokeStyle = '#34485a';
  for (const y of [6, height / 2, height - 6]) {
    context.beginPath();
    context.moveTo(0, y);
    context.lineTo(width, y);
    context.stroke();
  }

  const values = history.map(({ value }) => value);
  if (bars) {
    const scaleValue = Math.max(1, ...values.map(Math.abs));
    const positive = Math.max(0, ...values) / scaleValue;
    const negative = Math.min(0, ...values) / scaleValue;
    const span = positive - negative;
    const baseline = 6 + (span ? positive / span : 1) * (height - 12);
    const column = width / values.length;
    context.fillStyle = '#ffbf83';
    values.forEach((value, index) => {
      const barHeight = span ? (value / scaleValue / span) * (height - 12) : 0;
      context.fillRect(index * column, Math.min(baseline, baseline - barHeight), Math.max(1, column * .75), Math.max(1, Math.abs(barHeight)));
    });
    return;
  }
  const minimum = Math.min(...values);
  const maximum = Math.max(...values);
  const magnitude = Math.max(1, Math.abs(minimum), Math.abs(maximum));
  const range = maximum / magnitude - minimum / magnitude;
  const firstTime = history[0].time;
  const elapsed = history.at(-1).time - firstTime;
  let pointX = width / 2;
  let pointY = height / 2;
  context.beginPath();
  history.forEach(({ value, time }, index) => {
    pointX = elapsed ? 4 + ((time - firstTime) / elapsed) * (width - 8) : width / 2;
    pointY = range ? height - 6 - ((value / magnitude - minimum / magnitude) / range) * (height - 12) : height / 2;
    if (index === 0) context.moveTo(pointX, pointY);
    else context.lineTo(pointX, pointY);
  });
  context.strokeStyle = '#72e4cc';
  context.lineWidth = 2;
  context.stroke();
  context.beginPath();
  context.arc(pointX, pointY, 3, 0, Math.PI * 2);
  context.fillStyle = '#72e4cc';
  context.fill();
}

function renderValue(metric) {
  const { value, time } = metric.latest;
  const { content, info, picker } = metric;
  const previousChart = content.querySelector('canvas');
  if (previousChart) charts.unobserve(previousChart);
  const reading = element('p', 'reading', value === null ? '—' : formatValue.format(value));
  if (info.unit && value !== null) reading.append(element('small', '', info.unit));
  content.replaceChildren(reading);

  if (value === null) content.append(element('p', 'reading-meta', 'Chưa có giá trị đo'));
  if ((picker.value === 'trend' || picker.value === 'bars') && metric.history.length) {
    const chart = element('canvas', 'trend');
    chart.dataset.metric = metric.key;
    chart.setAttribute('role', 'img');
    chart.setAttribute('aria-label', `Biểu đồ ${info.label} với ${metric.history.length} mẫu gần nhất`);
    content.append(chart);
    charts.observe(chart);
  } else if (picker.value === 'meter' && value !== null) {
    const meter = element('meter', 'meter');
    meter.min = 0;
    meter.max = 100;
    meter.value = Math.max(0, Math.min(100, value));
    meter.setAttribute('aria-label', `${info.label} trên thang 0 đến 100`);
    content.append(meter, element('p', 'reading-meta', 'Thang 0–100'));
  } else if (value !== null) {
    content.append(element('p', 'reading-meta', dateFormat.format(time)));
  }
}

function addMetric(key) {
  const info = metricInfo(key);
  const card = element('article', 'metric');
  const header = element('div', 'metric-head');
  const picker = element('select');
  const container = element('div', 'view-picker');
  picker.setAttribute('aria-label', `Kiểu hiển thị ${info.label}`);
  for (const [value, label] of views) {
    const option = element('option', '', label);
    option.value = value;
    picker.append(option);
  }
  const preferenceKey = `weather:view:${key}`;
  let view = info.view;
  try {
    const saved = localStorage.getItem(preferenceKey);
    if (views.some(([value]) => value === saved)) view = saved;
  } catch { /* The dashboard also works with browser storage disabled. */ }
  picker.value = view;
  container.append(picker);
  header.append(element('h3', '', info.label), container);
  const content = element('div');
  card.append(header, content);
  grid.append(card);

  const metric = { key, info, history: [], picker, content };
  metrics.set(key, metric);
  picker.addEventListener('change', () => {
    try { localStorage.setItem(preferenceKey, picker.value); } catch { /* Optional preference. */ }
    renderValue(metric);
  });
  return metric;
}

function acceptReadings(readings) {
  const changed = new Set();
  for (const batch of readings) {
    if (batch.id <= (cursor ?? 0)) continue;
    cursor = batch.id;
    lastReceived = batch.receivedAt;
    const latestValues = new Map();
    for (const line of batch.uart.trimEnd().split(/\r?\n/)) {
      if (!line.trim()) continue;
      rawLines.push(line);
      for (const [key, value] of parseMetrics(line)) latestValues.set(key, value);
    }
    for (const [key, value] of latestValues) {
      if (!metrics.has(key) && metrics.size >= 24) continue;
      const metric = metrics.get(key) || addMetric(key);
      metric.latest = { value, time: batch.receivedAt };
      if (value !== null) {
        metric.history.push(metric.latest);
        if (metric.history.length > 120) metric.history.shift();
      }
      changed.add(metric);
    }
  }

  for (const metric of changed) renderValue(metric);
  document.querySelector('#empty-metrics').hidden = metrics.size > 0;
  document.querySelector('#metric-count').textContent = metrics.size ? `${metrics.size} chỉ số` : '';
  rawLines.splice(0, Math.max(0, rawLines.length - 60));
  if (rawLines.length) {
    const follow = raw.scrollHeight - raw.clientHeight - raw.scrollTop < 20;
    raw.textContent = rawLines.join('\n');
    if (follow) raw.scrollTop = raw.scrollHeight;
  }
  document.querySelector('#raw-count').textContent = `${rawLines.length} dòng`;
}

async function poll() {
  if (document.hidden) {
    setTimeout(poll, 10000);
    return;
  }
  try {
    const path = cursor === undefined ? '/api/readings' : `/api/readings?after=${cursor}`;
    const response = await fetch(path, { signal: AbortSignal.timeout(8000) });
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    acceptReadings((await response.json()).readings);
    reachable = true;
  } catch {
    reachable = false;
  } finally {
    refreshStatus();
    setTimeout(poll, 10000);
  }
}

poll();
setInterval(refreshStatus, 1000);
