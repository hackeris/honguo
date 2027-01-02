// SPDX-License-Identifier: GPL-3.0-or-later
export interface PanelSize {
  width: number;
  height: number;
}

export interface GuestPanel extends PanelSize {
  ppi: number;
}

export const PANEL_MODES: string[] = ['auto', 'native', '1920', '1600', '1440', '1280'];
export const DEFAULT_PANEL_MODE: string = 'native';

export function physicalDpi(x: number, y: number, density: number): number {
  if (x >= 120 && x <= 1000 && y >= 120 && y <= 1000) return Math.round((x + y) / 2);
  if (density >= 120 && density <= 1000) return Math.round(density);
  return 416;
}

// Match iDroid MacDesktop.resolveLocalGeometry. Automatic mode exposes a
// high-density panel to CoreDisplay. A manual cap selects a 1x desktop.
// Keep HarmonyOS's current display orientation. "native" removes the 2560
// cap if the frame fits both ikernel and the panel transport.
export function guestSize(width: number, height: number, dpi: number = 416, mode: string = DEFAULT_PANEL_MODE): GuestPanel {
  if (!Number.isFinite(width) || !Number.isFinite(height) || width <= 0 || height <= 0) {
    // An unavailable display should still permit a low-cost boot.
    return { width: 1280, height: 800, ppi: 120 };
  }
  const manual = PANEL_MODES.indexOf(mode) >= 2;
  const cap = manual ? Number(mode) : (mode === 'native' ? 4096 : 2560);
  const factor = Math.min(1, cap / Math.max(width, height), Math.sqrt(8294400 / (width * height)));
  // HiDPI needs an even pixel count along each axis.
  const w = Math.max(800, Math.floor(Math.round(width * factor) / 2) * 2);
  let h = Math.max(600, Math.floor(Math.round(height * factor) / 2) * 2);
  if (w * h > 8294400) h = Math.floor(8294400 / w / 2) * 2;
  const edge = Math.max(w, h);
  const ppi = manual ? (edge >= 1920 ? 160 : edge >= 1440 ? 144 : 120) : physicalDpi(dpi, dpi, 416);
  return { width: w, height: h, ppi: ppi };
}

// Fit the actual delivered picture. Never cut off the menu bar or Dock
// when rotating, resizing a floating window or reconnecting a session.
export function fitPanel(width: number, height: number, ratio: number): PanelSize {
  const w = Math.max(1, width);
  const h = Math.max(1, height);
  const aspect = Number.isFinite(ratio) && ratio > 0 ? ratio : 1.6;
  return { width: Math.min(w, h * aspect), height: Math.min(h, w / aspect) };
}

export function dockOffset(center: number, extent: number, size: number): number {
  const gap = Math.min(10, Math.max(0, (extent - size) / 2));
  return Math.max(gap, Math.min(extent - size - gap, center * extent - size / 2));
}

export function movedCenter(origin: number, delta: number, extent: number, size: number): number {
  if (extent <= size) return 0.5;
  return (dockOffset((origin + delta) / extent, extent, size) + size / 2) / extent;
}
