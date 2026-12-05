import {
  aqiLevel, formatValue, humidityState, lightState, metricInfo, parseMetrics, temperatureState,
} from './sensors.js';
import { metricIcon } from './visuals.js';

const grid = document.querySelector('#metric-grid');
const dateFormat = new Intl.DateTimeFormat('vi-VN', { dateStyle: 'short', timeStyle: 'medium' });
const metrics = new Map();
const views = [['value', 'Giá trị'], ['trend', 'Biểu đồ đường'], ['meter', 'Thanh mức'], ['bars', 'Biểu đồ cột']];
const kindOrder = { dust: 0, temperature: 1, humidity: 2, illuminance: 3, voltage: 4, current: 5, power: 6 };
const charts = new ResizeObserver((entries) => {
  for (const { target } of entries) {
    const metric = metrics.get(target.dataset.metric);
    if (metric && target.isConnected) drawTrend(target, metric.history, metric.picker.value === 'bars');
  }
});
let cursor;
const seen = new Map();
let activeNode = null;
let selectionVersion = 0;

function element(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}


function drawTrend(target, history, bars) {
  let chart = echarts.getInstanceByDom(target);
  if (!chart) chart = echarts.init(target);
  chart.setOption({animation: false, grid: {left: 45, right: 12, top: 12, bottom: 24},
    tooltip: {trigger: 'axis'}, xAxis: {type: 'time'}, yAxis: {type: 'value', scale: true},
    series: [{type: bars ? 'bar' : 'line', showSymbol: false, data: history.map(p => [p.time, p.value]),
      itemStyle: {color: '#216e53'}}]}, true);
  chart.resize();
}

function renderValue(metric) {
  const latest = metric.latest;
  const value = latest ? latest.value : null;
  const { card, content, health, info, picker } = metric;
  let state = null;
  let level = null;
  if (value !== null) {
    if (info.kind === 'temperature') state = temperatureState(value);
    else if (info.kind === 'humidity') state = humidityState(value);
    else if (info.kind === 'illuminance') state = lightState(value);
    else if (info.kind === 'dust') level = aqiLevel(value);
  }
  if (info.kind === 'dust') {
    card.dataset.level = level?.key ?? 'none';
    health.textContent = level?.label ?? '';
  } else if (state) {
    card.dataset.state = state;
  } else {
    delete card.dataset.state;
  }
  if (info.kind === 'temperature' || info.kind === 'illuminance') {
    const nextIcon = metricIcon(info.kind, state);
    if (nextIcon && metric.icon?.isConnected) {
      metric.icon.replaceWith(nextIcon);
      metric.icon = nextIcon;
    }
  }

  const previousChart = content.querySelector('.trend');
  if (previousChart) { charts.unobserve(previousChart); echarts.getInstanceByDom(previousChart)?.dispose(); }
  const reading = element('p', 'reading', value === null ? '—' : formatValue.format(value));
  if (info.unit && value !== null) reading.append(element('small', '', info.unit));
  content.replaceChildren(reading);

  if (value === null) content.append(element('p', 'reading-meta', 'Chưa có giá trị đo'));
  if ((picker.value === 'trend' || picker.value === 'bars') && metric.history.length) {
    const chart = element('div', 'trend');
    chart.dataset.metric = metric.key;
    chart.style.height = '180px';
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
    content.append(element('p', 'reading-meta', dateFormat.format(latest.time)));
  }
}

function insertMetric(card, kind) {
  const rank = kindOrder[kind] ?? 99;
  for (const existing of grid.children) {
    if ((kindOrder[existing.dataset.kind] ?? 99) > rank) {
      grid.insertBefore(card, existing);
      return;
    }
  }
  grid.append(card);
}

function addMetric(key) {
  const info = metricInfo(key);
  const card = element('article', 'metric');
  card.dataset.kind = info.kind;
  const header = element('div', 'metric-head');
  const heading = element('h3');
  const icon = metricIcon(info.kind, null);
  if (icon) heading.append(icon);
  heading.append(info.label);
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
  header.append(heading, container);
  const content = element('div');
  const health = element('p', 'metric-health');
  health.setAttribute('aria-live', 'polite');
  card.append(header, content, health);
  insertMetric(card, info.kind);

  const metric = { key, info, history: [], picker, content, card, health, icon };
  metrics.set(key, metric);
  picker.addEventListener('change', () => {
    try { localStorage.setItem(preferenceKey, picker.value); } catch { /* Optional preference. */ }
    renderValue(metric);
  });
  return metric;
}

function acceptReadings(readings) {
  const changed = new Set();
  const cutoff = Date.now() - 86400000;
  for (const [id, timestamp] of seen) if (timestamp < cutoff) seen.delete(id);
  for (const metric of metrics.values()) {
    const retained = metric.history.filter(point => point.time >= cutoff);
    if (retained.length !== metric.history.length) {
      metric.history = retained;
      changed.add(metric);
    }
    if (metric.latest && metric.latest.time < cutoff) {
      metric.latest = null;
      changed.add(metric);
    }
  }
  for (const batch of readings) {
    if (batch.receivedAt < cutoff) continue;
    if (seen.has(batch.id)) continue;
    seen.set(batch.id, batch.receivedAt);
    cursor = batch.id;
    const latestValues = new Map();
    for (const line of batch.uart.trimEnd().split(/\r?\n/)) {
      if (!line.trim()) continue;
      for (const [key, value] of parseMetrics(line)) latestValues.set(key, value);
    }
    for (const [key, value] of latestValues) {
      if (!metrics.has(key) && metrics.size >= 24) continue;
      const metric = metrics.get(key) || addMetric(key);
      const reading = { value, time: batch.receivedAt };
      if (!metric.latest || reading.time >= metric.latest.time) metric.latest = reading;
      if (value !== null) {
        metric.history.push(reading);
        metric.history.sort((a,b) => a.time-b.time);
        metric.history = metric.history.filter(p => p.time >= Date.now()-86400000).slice(-5000);
      }
      changed.add(metric);
    }
  }

  for (const metric of changed) renderValue(metric);
  document.querySelector('#empty-metrics').hidden = metrics.size > 0;
  document.querySelector('#metric-count').textContent = metrics.size ? `${metrics.size} chỉ số` : '';
}

export function selectReadingsNode(node) {
  if (node === activeNode) return;
  activeNode = node;
  selectionVersion++;
  cursor = undefined;
  for (const metric of metrics.values()) { const target = metric.content.querySelector(".trend"); if (target) echarts.getInstanceByDom(target)?.dispose(); }
  charts.disconnect();
  seen.clear();
  metrics.clear();
  grid.replaceChildren();
  acceptReadings([]);
}

export async function loadReadings() {
  if (activeNode === null) return;
  const version = selectionVersion;
  const params = new URLSearchParams({ node_id: activeNode });
  // Fetch the complete time window so late backfill is included.
  const response = await fetch('/api/readings?' + params, { signal: AbortSignal.timeout(8000) });
  if (!response.ok) throw new Error('readings');
  const { readings } = await response.json();
  if (version === selectionVersion) acceptReadings(readings);
}
