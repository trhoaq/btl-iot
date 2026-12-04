const NUMERIC = /^[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?$/i;

export const formatValue = new Intl.NumberFormat('vi-VN', { maximumSignificantDigits: 8 });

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
    return { label: 'Nhiệt độ', unit: '°C', view: 'trend' };
  }
  if (['humidity', 'hum', 'rh', 'doam'].includes(name)) {
    return { label: 'Độ ẩm', unit: '%', view: 'meter' };
  }
  if (['pressure', 'apsuat'].includes(name)) {
    return { label: 'Áp suất', unit: '', view: 'value' };
  }
  if (name === 'illuminance') return { label: 'Độ rọi', unit: 'lx', view: 'value' };
  if (name === 'dustdensity') return { label: 'Mật độ bụi', unit: '', view: 'bars' };
  if (name === 'voltage') return { label: 'Điện áp', unit: 'V', view: 'value' };
  if (name === 'current') return { label: 'Dòng điện', unit: 'A', view: 'value' };
  if (name === 'power') return { label: 'Công suất', unit: 'W', view: 'value' };
  return { label: key, unit: '', view: 'value' };
}
