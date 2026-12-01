/** Minimum full-screen transition time for the display hosting the window. */
export function pageTransitionDuration(width: number, height: number, xDpi: number, yDpi: number): number {
  if (!Number.isFinite(width) || !Number.isFinite(height) || !Number.isFinite(xDpi) || !Number.isFinite(yDpi) ||
    width <= 0 || height <= 0 || xDpi <= 0 || yDpi <= 0) return 300;
  const diagonal = Math.hypot(width / xDpi, height / yDpi);
  if (diagonal < 8.5) return 200;
  return diagonal <= 12 ? 250 : 300;
}
