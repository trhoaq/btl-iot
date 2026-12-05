const NS = 'http://www.w3.org/2000/svg';

export function icon(name, className = '') {
  const svg = document.createElementNS(NS, 'svg');
  svg.setAttribute('class', className ? `icon ${className}` : 'icon');
  svg.setAttribute('aria-hidden', 'true');
  svg.setAttribute('focusable', 'false');
  const use = document.createElementNS(NS, 'use');
  use.setAttribute('href', `#icon-${name}`);
  svg.append(use);
  return svg;
}

export function iconMarkup(name, className = 'env-icon') {
  return `<svg class="${className}" aria-hidden="true" focusable="false"><use href="#icon-${name}"></use></svg>`;
}

export function temperatureIconName(state) {
  if (state === 'hot') return 'sun';
  if (state === 'cold') return 'snowflake';
  return 'thermometer';
}

export function lightIconName(state) {
  return state === 'dark' ? 'moon' : 'sun';
}

export function temperatureIcon(state) {
  return icon(temperatureIconName(state));
}

export function lightIcon(state) {
  return icon(lightIconName(state));
}

export function humidityIcon() {
  return icon('droplet');
}

export function dustIcon() {
  return icon('dust');
}

export function metricIcon(kind, state) {
  if (kind === 'dust') return dustIcon();
  if (kind === 'temperature') return temperatureIcon(state);
  if (kind === 'humidity') return humidityIcon();
  if (kind === 'illuminance') return lightIcon(state);
  return null;
}
