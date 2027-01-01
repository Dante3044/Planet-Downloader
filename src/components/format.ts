const nf = (n: number, d: number) => n.toLocaleString("es-ES", { minimumFractionDigits: d, maximumFractionDigits: d, useGrouping: false });

export function bytes(n: number): string {
  if (n < 0) return "—";
  const units = ["B", "KB", "MB", "GB", "TB"];
  let i = 0;
  while (n >= 1024 && i < units.length - 1) { n /= 1024; i++; }
  return `${nf(n, i >= 3 ? 2 : n < 100 && i === 2 && n % 1 ? 1 : 0)} ${units[i]}`;
}
export const mbs = (n: number) => `${nf(n / 1048576, n ? 2 : 0)} MB/s`;
export const mbps = (n: number) => `${nf((n * 8) / 1e6, 0)} Mbps`;
export const rowSpeed = (n: number) => (n <= 0 ? "—" : `${nf(n / 1048576, 1)} MB/s`);
export const percent = (done: number, size: number) => (size > 0 ? Math.min(100, (done / size) * 100) : 0);
export const pctText = (p: number) => `${nf(p, p === 0 || p >= 100 ? 0 : 1)}%`;
export function duration(s: number): string {
  if (s < 0 || !isFinite(s)) return "—";
  s = Math.round(s);
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60);
  return h ? `${h}h ${m}m` : m ? `${m}m ${s % 60}s` : `${s}s`;
}
export function date(ms: number): string {
  const d = new Date(ms);
  const month = ["Ene", "Feb", "Mar", "Abr", "May", "Jun", "Jul", "Ago", "Sep", "Oct", "Nov", "Dic"][d.getMonth()];
  const two = (n: number) => String(n).padStart(2, "0");
  return `${two(d.getDate())} ${month} ${two(d.getHours())}:${two(d.getMinutes())}`;
}
