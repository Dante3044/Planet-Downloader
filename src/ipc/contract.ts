// Mirror of the JSON contract implemented in native/src/core/controller.cpp (see docs/IPC.md).
export type Status = "waiting" | "downloading" | "processing" | "paused" | "stopped" | "completed" | "error";
export type Category = "general" | "compressed" | "documents" | "music" | "programs" | "video";

export interface Job {
  id: string; url: string; name: string; kind: "direct" | "media"; mode: "video" | "audio";
  category: Category; queue: 0 | 1 | 2; status: Status; size: number; done: number; speed: number;
  eta: number; createdAt: number; detail: string; error: string; path: string;
}
export interface Site { host: string; username: string; password: string; cookiesFile: string }
export interface Settings {
  general: {
    launchAtStartup: boolean; startMinimized: boolean; minimizeToTray: boolean; closeToTray: boolean;
    clipboardSuggest: boolean; notifyOnComplete: boolean; hotkeysEnabled: boolean; hotkeyAddUrl: string; hotkeyToggle: string;
  };
  appearance: { translucency: boolean; opacity: number; backdrop: "acrylic" | "mica"; speedUnit: "mbps" | "mbs" };
  fileTypes: { compressed: string; documents: string; music: string; programs: string; video: string; mediaHosts: string };
  save: { baseDir: string; tempDir: string; conflict: "rename" | "overwrite"; folders: Record<Category, string> };
  connection: {
    maxConnections: number; minSegmentKB: number; maxConcurrent: number; speedLimitKBs: number; retries: number;
    retryDelaySec: number; connectTimeoutSec: number; userAgent: string; ytDlpPath: string; ffmpegPath: string;
  };
  proxy: {
    mode: "direct" | "system" | "http" | "socks4" | "socks4a" | "socks5" | "socks5h";
    host: string; port: number; username: string; password: string; bypass: string; testUrl: string;
  };
  network: { dialupEnabled: boolean; dialupEntry: string; dialupHangup: boolean; requiredAdapter: string; sites: Site[] };
}
export interface EngineState {
  jobs: Job[]; queueRunning: boolean;
  stats: { speed: number; freeBytes: number; blocked: boolean };
}
export interface Bootstrap {
  registered: boolean;
  profile: { registered: boolean; username: string; localId: string; createdAt: number } | null;
  host: { native: boolean; version: string; backdropMode: "backdrop" | "layered" | "opaque" };
  settings: Settings;
  state: EngineState;
}
export type MediaInfo =
  | { kind: "direct"; url: string; filename: string; size: number; resumable: boolean; category: Category; warning: string }
  | { kind: "media"; url: string; title: string; uploader: string; duration: number; thumbnail: string; videoHeights: number[]; hasVideo: boolean; audioFormats: string[] };

export interface AddParams {
  url: string; filename: string; kind: "direct" | "media"; mode?: "video" | "audio"; height?: number;
  container?: string; audioFormat?: string; category: string; queue: number; startNow: boolean; size?: number;
}
export interface ToolInfo { found: boolean; path: string; version: string }

export interface Methods {
  "app.bootstrap": [object, Bootstrap];
  "profile.register": [{ username: string }, unknown];
  "settings.save": [{ settings: Settings }, { settings: Settings; warnings: string[]; backdropMode: Bootstrap["host"]["backdropMode"] }];
  "jobs.inspect": [{ url: string }, MediaInfo];
  "jobs.add": [AddParams, unknown];
  "jobs.resume": [{ ids: string[] }, unknown];
  "jobs.pause": [{ ids: string[] }, unknown];
  "jobs.stop": [{ ids: string[] }, unknown];
  "jobs.stopAll": [object, unknown];
  "jobs.delete": [{ ids: string[]; deleteFiles: boolean }, unknown];
  "jobs.deleteCompleted": [{ deleteFiles: boolean }, unknown];
  "jobs.setQueue": [{ ids: string[]; queue: number }, unknown];
  "jobs.redownload": [{ ids: string[] }, unknown];
  "jobs.open": [{ id: string }, unknown];
  "jobs.reveal": [{ id: string }, unknown];
  "queue.start": [object, unknown];
  "queue.stop": [object, unknown];
  "tools.status": [object, { ytDlp: ToolInfo; ffmpeg: ToolInfo; deno: ToolInfo }];
  "proxy.test": [{ proxy: Settings["proxy"] }, { ms: number; bytes: number }];
  "net.adapters": [object, { dialup: string[]; tunnels: { name: string; up: boolean }[] }];
  "dialup.connect": [{ entry: string }, unknown];
  "dialup.disconnect": [object, unknown];
  "dialog.pickFolder": [{ current: string }, { path: string }];
  "dialog.pickFile": [object, { path: string }];
}
export interface Events {
  state: EngineState;
  "clipboard.suggestion": { url: string };
  "ui.command": { command: "addUrl"; url?: string };
  notice: { level: "info" | "warn" | "error"; message: string };
}
