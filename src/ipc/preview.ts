// Browser-only stand-in for the C++ engine so the UI can be exercised without Windows.
// It simulates progress and stores state in localStorage. It never downloads anything.
import type { Bootstrap, Category, Job, Settings, Status } from "./contract";
import type { Transport } from "./bridge";

const KEY = "planet-downloader-preview-v1";
const MB = 1024 * 1024;
const GB = 1024 * MB;

export const defaultSettings: Settings = {
  general: { launchAtStartup: false, startMinimized: true, minimizeToTray: true, closeToTray: true, clipboardSuggest: false,
    notifyOnComplete: true, hotkeysEnabled: true, hotkeyAddUrl: "Ctrl+Alt+U", hotkeyToggle: "Ctrl+Alt+P" },
  appearance: { translucency: true, opacity: 88, backdrop: "acrylic", speedUnit: "mbps" },
  fileTypes: { compressed: "zip rar 7z gz xz bz2 tar iso", documents: "pdf doc docx xls xlsx ppt pptx txt epub csv",
    music: "mp3 wav flac aac ogg m4a opus", programs: "exe msi msix apk dmg deb appx", video: "mp4 mkv webm avi mov wmv flv m4v",
    mediaHosts: "youtube.com youtu.be instagram.com facebook.com fb.watch tiktok.com x.com twitter.com vimeo.com soundcloud.com twitch.tv dailymotion.com" },
  save: { baseDir: "C:\\Users\\Usuario\\Downloads\\Planet Downloader", tempDir: "C:\\Users\\Usuario\\AppData\\Roaming\\PlanetDownloader\\temp",
    conflict: "rename", folders: { general: "", compressed: "Compressed", documents: "Documents", music: "Music", programs: "Programs", video: "Video" } },
  connection: { maxConnections: 16, minSegmentKB: 1024, maxConcurrent: 3, speedLimitKBs: 0, retries: 3, retryDelaySec: 3,
    connectTimeoutSec: 20, userAgent: "PlanetDownloader/1.0", ytDlpPath: "", ffmpegPath: "" },
  proxy: { mode: "direct", host: "", port: 1080, username: "", password: "", bypass: "localhost,127.0.0.1", testUrl: "https://www.example.com/" },
  network: { dialupEnabled: false, dialupEntry: "", dialupHangup: true, requiredAdapter: "", sites: [] },
};

const at = (day: number, month: number, h: number, m: number) => new Date(month === 0 ? 2027 : 2026, month, day, h, m).getTime();

function sample(i: number, name: string, category: Category, queue: 0 | 1 | 2, size: number, pct: number, status: Status, createdAt: number, detail = ""): Job {
  const speed = status === "downloading" ? (i === 1 ? 14.8 : 11.4) * MB : 0;
  return { id: "demo" + i, url: "https://example.com/" + encodeURIComponent(name), name, kind: "direct", mode: "video", category, queue,
    status, size, done: Math.round(size * pct), speed, eta: speed ? Math.round((size * (1 - pct)) / speed) : -1, createdAt, detail, error: "", path: "" };
}
const seed = (): Job[] => [
  sample(1, "FROMS04E10_4K_HDR.rar", "compressed", 1, 3.5 * GB, 0.426, "downloading", at(1, 0, 10, 12), "16 conexiones activas"),
  sample(2, "Mezcla_Voces_2027_Masterclass_2160p.mp4", "video", 1, 1.8 * GB, 0.682, "downloading", at(1, 0, 10, 18), "YouTube 4K"),
  sample(3, "Session_Acoustic_Live_24bit.flac", "music", 0, 412 * MB, 0.245, "paused", at(1, 0, 9, 50), "Audio Lossless"),
  sample(4, "PlanetSynth_Installer_v2.4.exe", "programs", 0, 215 * MB, 1, "completed", at(31, 11, 22, 14)),
  sample(5, "Pack_Drums_Industrial_Vol3.zip", "compressed", 0, 1.25 * GB, 1, "completed", at(31, 11, 20, 5)),
  sample(6, "Manual_Acustica_Estudio_2027.pdf", "documents", 0, 48.5 * MB, 1, "completed", at(31, 11, 18, 30)),
  sample(7, "Vocal_Take_Final_03.wav", "music", 0, 164 * MB, 1, "completed", at(30, 11, 23, 41), "WAV 48kHz / 24bit"),
  sample(8, "Instagram_Reel_MixBreakdown.mp4", "video", 2, 96 * MB, 0, "stopped", at(30, 11, 21, 10)),
  sample(9, "Windows_SDK_Tools_2027.iso", "compressed", 1, 4.51 * GB, 0.158, "paused", at(30, 11, 19, 22), "Pausado por usuario"),
];

interface Store { profile: Bootstrap["profile"]; settings: Settings; jobs: Job[]; queueRunning: boolean }

function load(): Store {
  try {
    const raw = localStorage.getItem(KEY);
    if (raw) return JSON.parse(raw) as Store;
  } catch { /* storage blocked: keep in memory */ }
  return { profile: null, settings: structuredClone(defaultSettings), jobs: seed(), queueRunning: false };
}

const db = load();
const save = () => {
  try { localStorage.setItem(KEY, JSON.stringify(db)); } catch { /* storage blocked */ }
};
let send: (m: string) => void = () => {};
const pendingStates: Status[] = ["waiting", "downloading", "processing"];
const state = () => ({
  jobs: db.jobs, queueRunning: db.queueRunning,
  stats: { speed: db.jobs.reduce((a, j) => a + j.speed, 0), freeBytes: 1.42 * 1024 * GB, blocked: false },
});
const emit = () => send(JSON.stringify({ v: 1, event: "state", data: state() }));
const halt = (j: Job, status: Status) => Object.assign(j, { status, speed: 0, eta: -1, detail: "" });

function queue(run: boolean) {
  db.queueRunning = run;
  for (const j of db.jobs) {
    if (!j.queue) continue;
    if (run && ["paused", "stopped", "error"].includes(j.status)) j.status = "waiting";
    if (!run && pendingStates.includes(j.status)) halt(j, "paused");
  }
}

function handle(method: string, p: any): unknown {
  const picked = () => db.jobs.filter((j) => p.ids.includes(j.id));
  switch (method) {
    case "app.bootstrap":
      return { registered: !!db.profile, profile: db.profile, host: { native: false, version: "preview", backdropMode: "backdrop" },
        settings: db.settings, state: state() };
    case "profile.register": {
      if (db.profile) throw new Error("already_registered");
      const username = String(p.username).trim();
      if (username.length < 2 || username.length > 64) throw new Error("El nombre debe tener entre 2 y 64 caracteres");
      db.profile = { registered: true, username, localId: Math.random().toString(16).slice(2, 14), createdAt: Date.now() };
      return { profile: db.profile };
    }
    case "settings.save":
      db.settings = p.settings;
      return { settings: db.settings, warnings: [], backdropMode: "backdrop" };
    case "jobs.inspect": {
      const u = new URL(p.url);
      if (!/^(https?|ftps?):$/.test(u.protocol)) throw new Error("Pegue una URL completa http, https o ftp");
      const media = db.settings.fileTypes.mediaHosts.split(/\s+/).some((h) => u.hostname === h || u.hostname.endsWith("." + h));
      if (media)
        return { kind: "media", url: p.url, title: "Ejemplo de vídeo (vista previa: yt-dlp solo se ejecuta en Windows)",
          uploader: u.hostname, duration: 754, thumbnail: "", videoHeights: [2160, 1440, 1080, 720, 480], hasVideo: true, audioFormats: ["mp3", "wav", "flac"] };
      const filename = decodeURIComponent(u.pathname.split("/").pop() || "download");
      const ext = filename.split(".").pop()?.toLowerCase() ?? "";
      const category = (["compressed", "documents", "music", "programs", "video"] as const).find((c) => db.settings.fileTypes[c].split(/\s+/).includes(ext)) ?? "general";
      return { kind: "direct", url: p.url, filename, size: -1, resumable: false, category, warning: "Vista previa: no se contacta al servidor." };
    }
    case "jobs.add":
      db.jobs.unshift({ id: "p" + Date.now(), url: p.url, name: p.filename, kind: p.kind, mode: p.mode ?? "video",
        category: p.category || (p.mode === "audio" ? "music" : "video"), queue: p.queue,
        status: p.startNow || (db.queueRunning && p.queue) ? "waiting" : "stopped",
        size: p.size > 0 ? p.size : 180 * MB, done: 0, speed: 0, eta: -1, createdAt: Date.now(), detail: "", error: "", path: "" });
      break;
    case "jobs.resume": picked().forEach((j) => { if (j.status !== "completed" && !pendingStates.includes(j.status)) j.status = "waiting"; }); break;
    case "jobs.pause": picked().forEach((j) => pendingStates.includes(j.status) && halt(j, "paused")); break;
    case "jobs.stop": picked().forEach((j) => j.status !== "completed" && halt(j, "stopped")); break;
    case "jobs.stopAll": db.queueRunning = false; db.jobs.forEach((j) => pendingStates.includes(j.status) && halt(j, "stopped")); break;
    case "jobs.delete": db.jobs = db.jobs.filter((j) => !p.ids.includes(j.id)); break;
    case "jobs.deleteCompleted": db.jobs = db.jobs.filter((j) => j.status !== "completed"); break;
    case "jobs.setQueue": picked().forEach((j) => (j.queue = p.queue)); break;
    case "jobs.redownload": picked().forEach((j) => { if (!pendingStates.includes(j.status)) Object.assign(j, { done: 0, status: "waiting" }); }); break;
    case "queue.start": queue(true); break;
    case "queue.stop": queue(false); break;
    case "net.adapters": return { dialup: [], tunnels: [] };
    default: throw new Error("Disponible solo en la aplicación de Windows");
  }
  return { queueRunning: db.queueRunning };
}

function simulate() {
  const s = db.settings.connection;
  let active = db.jobs.filter((j) => j.status === "downloading");
  const waiting = db.jobs.filter((j) => j.status === "waiting").sort((a, b) => a.queue - b.queue || a.createdAt - b.createdAt);
  for (const j of waiting.slice(0, Math.max(0, s.maxConcurrent - active.length))) j.status = "downloading";
  active = db.jobs.filter((j) => j.status === "downloading");
  for (const j of active) {
    let speed = (10 + Math.random() * 5) * MB;
    if (s.speedLimitKBs) speed = Math.min(speed, (s.speedLimitKBs * 1024) / active.length);
    j.speed = speed;
    j.done = Math.min(j.size, j.done + speed * 0.7);
    j.eta = Math.round((j.size - j.done) / speed);
    j.detail = `${s.maxConnections} conexiones (simulado)`;
    if (j.done >= j.size) halt(j, "completed");
  }
  if (db.queueRunning && !db.jobs.some((j) => j.queue && pendingStates.includes(j.status))) db.queueRunning = false;
  if (active.length || waiting.length) { save(); emit(); }
}

export const previewTransport: Transport = {
  listen: (h) => {
    send = h;
    setInterval(simulate, 700);
  },
  post(raw) {
    const { id, method, params } = JSON.parse(raw);
    setTimeout(() => {
      try {
        const result = handle(method, params);
        save();
        send(JSON.stringify({ v: 1, id, ok: true, result }));
        if (method.startsWith("jobs.") || method.startsWith("queue.")) emit();
      } catch (e) {
        send(JSON.stringify({ v: 1, id, ok: false, error: { code: "error", message: (e as Error).message } }));
      }
    }, 30);
  },
};
