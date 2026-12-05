const NUMERIC = /^[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?$/i;

export const formatValue = new Intl.NumberFormat('vi-VN', { maximumSignificantDigits: 8 });

export const AQI_LEVELS = [
  { max: 35, key: 'good', label: 'Tốt' },
  { max: 75, key: 'moderate', label: 'Trung bình' },
  { max: 150, key: 'poor', label: 'Kém' },
  { max: 250, key: 'bad', label: 'Xấu' },
  { max: Infinity, key: 'hazard', label: 'Nguy hại' },
];

export function aqiLevel(value) {
  if (!Number.isFinite(value)) return null;
  return AQI_LEVELS.find((level) => value <= level.max) ?? null;
}

export function temperatureState(value) {
  if (!Number.isFinite(value)) return null;
  if (value >= 30) return 'hot';
  if (value <= 18) return 'cold';
  return 'mild';
}

export function humidityState(value) {
  if (!Number.isFinite(value)) return null;
  if (value > 70) return 'humid';
  if (value < 40) return 'dry';
  return 'normal';
}

export function lightState(value) {
  if (!Number.isFinite(value)) return null;
  return value < 50 ? 'dark' : 'bright';
}

export function parseMetrics(line) {
  if (line.trimStart().startsWith('{')) {
    try {
      const message = JSON.parse(line);
      const data = message.data;
      const nested = data !== null && typeof data === 'object' && !Array.isArray(data);
      return Object.entries(nested ? data : message).filter(([key, value]) =>
        key.trim() && key.length <= 80 && (Number.isFinite(value) || (nested && value === null)));
    } catch {
      return [];
    }
  }

  return line.split(/[,;]/).flatMap((pair) => {
    const match = /^\s*([^=,;\u0000-\u001f]{1,80}?)\s*=\s*(\S+)\s*$/.exec(pair);
    if (!match || !NUMERIC.test(match[2]) || !Number.isFinite(Number(match[2]))) return [];
    const key = match[1].trim();
    return key ? [[key, Number(match[2])]] : [];
  });
}

export function metricInfo(key) {
  const name = key.toLowerCase().normalize('NFD').replace(/\p{Diacritic}/gu, '').replace(/[\s_-]+/g, '');
  if (['temperature', 'tempc', 'temp', 'nhietdo'].includes(name)) {
    return { label: 'Nhiệt độ', unit: '°C', view: 'trend', kind: 'temperature' };
  }
  if (['humidity', 'hum', 'rh', 'doam'].includes(name)) {
    return { label: 'Độ ẩm', unit: '%', view: 'meter', kind: 'humidity' };
  }
  if (['pressure', 'apsuat'].includes(name)) {
    return { label: 'Áp suất', unit: '', view: 'value', kind: 'pressure' };
  }
  if (name === 'illuminance') return { label: 'Độ rọi', unit: 'lx', view: 'value', kind: 'illuminance' };
  if (name === 'dustdensity') return { label: 'Mật độ bụi', unit: '', view: 'bars', kind: 'dust' };
  if (name === 'voltage') return { label: 'Điện áp', unit: 'V', view: 'value', kind: 'voltage' };
  if (name === 'current') return { label: 'Dòng điện', unit: 'A', view: 'value', kind: 'current' };
  if (name === 'power') return { label: 'Công suất', unit: 'W', view: 'value', kind: 'power' };
  return { label: key, unit: '', view: 'value', kind: 'other' };
}
