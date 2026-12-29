// SPDX-License-Identifier: GPL-3.0-or-later
export interface PanelSize {
  width: number;
  height: number;
}

// Keep the previous desktop's 1280-pixel long edge, with the aspect
// ratio of the target display. The guest requires at least 800 x 600.
export function guestSize(width: number, height: number): PanelSize {
  if (!Number.isFinite(width) || !Number.isFinite(height) || width <= 0 || height <= 0) {
    return { width: 1280, height: 800 };
  }
  const scale = Math.min(1, 1280 / Math.max(width, height));
  return {
    width: Math.max(800, Math.round(width * scale / 8) * 8),
    height: Math.max(600, Math.round(height * scale / 8) * 8)
  };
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
