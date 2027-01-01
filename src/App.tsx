import { useCallback, useEffect, useMemo, useRef, useState, type MouseEvent } from "react";
import AddUrl from "./components/AddUrl";
import Options from "./components/Options";
import { bytes, date, duration, mbps, mbs, pctText, percent, rowSpeed } from "./components/format";
import { GearIcon, Icon, Modal, PlusIcon, TrashIcon } from "./components/ui";
import { call, isNative, on } from "./ipc/bridge";
import type { Bootstrap, EngineState, Job, Settings } from "./ipc/contract";
import logo from "./assets/logo.png";

const isPending = (j: Job) => j.status === "waiting" || j.status === "downloading" || j.status === "processing";

const views: { id: string; label: string; icon: string; match: (j: Job) => boolean }[] = [
  { id: "all", label: "Todas las descargas", icon: "download", match: () => true },
  { id: "compressed", label: "Comprimido", icon: "archive", match: (j) => j.category === "compressed" },
  { id: "documents", label: "Documentos", icon: "file", match: (j) => j.category === "documents" },
  { id: "music", label: "Música", icon: "music", match: (j) => j.category === "music" },
  { id: "programs", label: "Programas", icon: "app", match: (j) => j.category === "programs" },
  { id: "video", label: "Vídeo", icon: "camera", match: (j) => j.category === "video" },
  { id: "unfinished", label: "No finalizadas", icon: "clock", match: (j) => j.status !== "completed" },
  { id: "finished", label: "Finalizadas", icon: "check", match: (j) => j.status === "completed" },
  { id: "queues", label: "Colas", icon: "queue", match: (j) => j.queue > 0 },
];

function fileIcon(j: Job) {
  if (/\.wav$/i.test(j.name)) return "wave";
  if (/\.pdf$/i.test(j.name)) return "doc";
  return { compressed: "archive", documents: "file", music: "music", programs: "app", video: "video", general: "file" }[j.category];
}

const statusText: Record<Job["status"], string> = { waiting: "En espera", downloading: "Descargando", processing: "Procesando", paused: "Pausado", stopped: "Detenido", completed: "Completo", error: "Error" };

function detailText(j: Job) {
  if (j.status === "error") return j.error;
  if (j.detail) return j.detail;
  if (j.queue && j.status === "stopped") return `En cola Q${j.queue}`;
  return statusText[j.status];
}

type Toast = { id: number; text: string; level: "info" | "warn" | "error"; action?: { label: string; run: () => void } };

export default function App() {
  const [boot, setBoot] = useState<Bootstrap | null>(null);
  const [fatal, setFatal] = useState("");
  const [engine, setEngine] = useState<EngineState>({ jobs: [], queueRunning: false, stats: { speed: 0, freeBytes: -1, blocked: false } });
  const [settings, setSettings] = useState<Settings | null>(null);
  const [view, setView] = useState("all");
  const [search, setSearch] = useState("");
  const [selected, setSelected] = useState<string[]>([]);
  const [anchor, setAnchor] = useState("");
  const [addUrl, setAddUrl] = useState<string | null>(null);
  const [optionsTab, setOptionsTab] = useState<number | null>(null);
  const [confirm, setConfirm] = useState<"selected" | "completed" | null>(null);
  const [deleteFiles, setDeleteFiles] = useState(false);
  const [menu, setMenu] = useState<{ x: number; y: number } | null>(null);
  const [quick, setQuick] = useState(false);
  const [dragOpacity, setDragOpacity] = useState<number | null>(null);
  const [toasts, setToasts] = useState<Toast[]>([]);
  const [username, setUsername] = useState("");
  const [hidden, setHidden] = useState(false); // preview-only tray simulation
  const [trayMenu, setTrayMenu] = useState(false);
  const [maximized, setMaximized] = useState(false);
  const toastId = useRef(0);

  const toast = useCallback((text: string, level: Toast["level"] = "info", action?: Toast["action"]) => {
    const id = ++toastId.current;
    setToasts((t) => [...t.slice(-3), { id, text, level, action }]);
    setTimeout(() => setToasts((t) => t.filter((x) => x.id !== id)), action ? 12000 : 5000);
  }, []);
  const fail = useCallback((e: unknown) => toast((e as Error).message, "error"), [toast]);

  const bootstrap = useCallback(async () => {
    const b = await call("app.bootstrap", {});
    setBoot(b); setSettings(b.settings); setEngine(b.state);
  }, []);

  useEffect(() => {
    const off = [
      on("state", setEngine),
      on("notice", (n) => toast(n.message, n.level)),
      on("ui.command", (c) => { setOptionsTab(null); setAddUrl(c.url ?? ""); }),
      on("clipboard.suggestion", ({ url }) => toast("Enlace copiado: " + url.slice(0, 60), "info", { label: "Agregar", run: () => setAddUrl(url) })),
    ];
    bootstrap().catch((e) => setFatal(e.message));
    return () => off.forEach((f) => f());
  }, [bootstrap, toast]);

  const jobs = engine.jobs;
  const current = views.find((v) => v.id === view)!;
  const visible = useMemo(() => jobs.filter((j) => current.match(j) && j.name.toLowerCase().includes(search.trim().toLowerCase())), [jobs, current, search]);
  // Actions only apply to rows the user can currently see.
  const picked = visible.filter((j) => selected.includes(j.id));
  const ids = picked.map((j) => j.id);
  const canPause = picked.length > 0 && picked.every(isPending);
  const canResume = picked.some((j) => !isPending(j) && j.status !== "completed");
  const canStop = picked.some((j) => isPending(j) || j.status === "paused");
  const completed = jobs.filter((j) => j.status === "completed").length;
  const active = jobs.filter((j) => j.status === "downloading" || j.status === "processing").length;
  const queueable = jobs.some((j) => j.queue > 0 && j.status !== "completed");

  const act = (p: Promise<unknown>) => void p.catch(fail);
  const resumeOrPause = () => act(call(canPause ? "jobs.pause" : "jobs.resume", { ids }));

  async function saveSettings(next: Settings): Promise<boolean> {
    try {
      const r = await call("settings.save", { settings: next });
      setSettings(r.settings);
      setBoot((b) => b && { ...b, host: { ...b.host, backdropMode: r.backdropMode } });
      r.warnings.forEach((w) => toast(w, "warn"));
      return true;
    } catch (e) { fail(e); return false; }
  }

  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (addUrl !== null || optionsTab !== null || confirm || !boot?.registered || (e.target as HTMLElement).matches("input,textarea,select")) return;
      if (e.key === "Delete" && ids.length) setConfirm("selected");
      if (e.key === "a" && e.ctrlKey) { e.preventDefault(); setSelected(visible.map((j) => j.id)); }
      if (e.key === "Escape") { setSelected([]); setMenu(null); setQuick(false); }
    };
    window.addEventListener("keydown", key);
    return () => window.removeEventListener("keydown", key);
  });

  if (fatal) return <div className="p-10 text-[#ff6270]">No se pudo iniciar: {fatal}</div>;
  if (!boot || !settings) return null;

  const unit = settings.appearance.speedUnit;
  const alpha = settings.appearance.translucency && boot.host.backdropMode === "backdrop" ? (dragOpacity ?? settings.appearance.opacity) / 100 : 1;
  const commitOpacity = () => {
    if (dragOpacity === null) return;
    void saveSettings({ ...settings, appearance: { ...settings.appearance, opacity: dragOpacity } }).then(() => setDragOpacity(null));
  };

  function select(e: MouseEvent, id: string) {
    if (e.shiftKey && anchor) {
      const list = visible.map((j) => j.id);
      const [a, b] = [list.indexOf(anchor), list.indexOf(id)].sort((x, y) => x - y);
      if (a >= 0) return setSelected(list.slice(a, b + 1));
    }
    setAnchor(id);
    setSelected((s) => (e.ctrlKey || e.metaKey ? (s.includes(id) ? s.filter((x) => x !== id) : [...s, id]) : [id]));
  }

  const single = picked.length === 1 ? picked[0] : null;
  const menuItems: [string, boolean, () => void][] = [
    [canPause ? "Pausar" : "Reanudar", canPause || canResume, resumeOrPause],
    ["Detener", canStop, () => act(call("jobs.stop", { ids }))],
    ["Abrir archivo", single?.status === "completed", () => act(call("jobs.open", { id: single!.id }))],
    ["Abrir carpeta", !!single, () => act(call("jobs.reveal", { id: single!.id }))],
    ["Poner en cola Q1", picked.some((j) => j.queue !== 1), () => act(call("jobs.setQueue", { ids, queue: 1 }))],
    ["Poner en cola Q2", picked.some((j) => j.queue !== 2), () => act(call("jobs.setQueue", { ids, queue: 2 }))],
    ["Quitar de la cola", picked.some((j) => j.queue > 0), () => act(call("jobs.setQueue", { ids, queue: 0 }))],
    ["Volver a descargar", picked.some((j) => !isPending(j)), () => act(call("jobs.redownload", { ids }))],
    ["Copiar enlace", !!single, () => act(navigator.clipboard.writeText(single!.url).then(() => toast("Enlace copiado")))],
    ["Eliminar…", ids.length > 0, () => setConfirm("selected")],
  ];

  const windowNode = (
    <div className="app-window flex h-full flex-col overflow-hidden" style={{ ["--a" as string]: alpha }} onClick={() => { setMenu(null); setQuick(false); }} onContextMenu={(e) => e.preventDefault()}>
      {!isNative && (
        <div className="flex h-9 shrink-0 items-center gap-2 pl-3 text-xs text-zinc-300">
          <img src={logo} alt="" className="h-4 w-4" /> Planet Downloader
          <span className="rounded bg-amber-500/15 px-2 py-0.5 text-[10px] text-amber-300">Vista previa · motor simulado</span>
          <div className="ml-auto flex h-full">
            <button className="win-btn" aria-label="Minimizar" onClick={() => settings.general.minimizeToTray ? setHidden(true) : toast("“Minimizar a la bandeja” está desactivado: Windows usaría la barra de tareas")}><Icon name="min" /></button>
            <button className="win-btn" aria-label="Maximizar" onClick={() => setMaximized((m) => !m)}><Icon name="max" /></button>
            <button className="win-btn hover:!bg-[#ff2a3c]" aria-label="Cerrar" onClick={() => settings.general.closeToTray ? setHidden(true) : toast("“Cerrar a la bandeja” está desactivado: en Windows la app saldría")}><Icon name="close" /></button>
          </div>
        </div>
      )}

      <header className="surface-2 flex shrink-0 items-center gap-3 border-b border-white/10 px-5 py-3">
        <img src={logo} alt="Logo de Planet Downloader" className="h-9 w-9" />
        <h1 className="text-xl font-bold tracking-tight">Planet Downloader</h1>
        <button id="speed-readout" title="Cambiar unidad Mbps / MB/s" className="btn ml-auto tabular-nums"
          onClick={() => void saveSettings({ ...settings, appearance: { ...settings.appearance, speedUnit: unit === "mbps" ? "mbs" : "mbps" } })}>
          <span className={`h-2 w-2 rounded-full bg-[#ff2a3c] ${active ? "animate-pulse" : "opacity-50"}`} />
          En vivo: {unit === "mbps" ? mbps(engine.stats.speed) : mbs(engine.stats.speed)}
        </button>
        <div className="relative" onClick={(e) => e.stopPropagation()}>
          <button id="btn-appearance" className="btn !px-2" title="Transparencia" aria-expanded={quick} onClick={() => setQuick((q) => !q)}><Icon name="sliders" /></button>
          {quick && (
            <div className="popup top-10 right-0 w-64 space-y-3 p-4 text-sm">
              <label className="flex items-center gap-2"><input type="checkbox" className="accent-[#ff2a3c]" checked={settings.appearance.translucency} onChange={(e) => void saveSettings({ ...settings, appearance: { ...settings.appearance, translucency: e.target.checked } })} />Semitransparencia</label>
              <label className="label">Opacidad {dragOpacity ?? settings.appearance.opacity}%
                <input type="range" min={60} max={100} className="accent-[#ff2a3c]" disabled={!settings.appearance.translucency} value={dragOpacity ?? settings.appearance.opacity}
                  onChange={(e) => setDragOpacity(Number(e.target.value))} onPointerUp={commitOpacity} onKeyUp={commitOpacity} />
              </label>
              {boot.profile && <p className="text-xs text-zinc-500">Registrado como {boot.profile.username}</p>}
            </div>
          )}
        </div>
      </header>

      <nav className="surface-2 flex shrink-0 flex-wrap items-center gap-2.5 border-b border-white/10 px-5 py-3" aria-label="Barra de herramientas">
        <button id="btn-add-url" className="btn btn-primary" onClick={() => setAddUrl("")}><PlusIcon />Agregar URL</button>
        <button id="btn-resume" className="btn" disabled={!canPause && !canResume} onClick={resumeOrPause}><Icon name={canPause ? "pause" : "play"} />{canPause ? "Pausar" : "Reanudar"}</button>
        <button id="btn-stop" className="btn" disabled={!canStop} onClick={() => act(call("jobs.stop", { ids }))}><Icon name="stop" className="h-4 w-4 text-[#ff2a3c]" />Detener</button>
        <button id="btn-stop-all" className="btn" disabled={!jobs.some(isPending)} onClick={() => act(call("jobs.stopAll", {}))}><Icon name="stop" className="h-4 w-4 text-[#ff2a3c]" />Detener todas</button>
        <span className="sep" />
        <button id="btn-delete" className="btn" disabled={!ids.length} onClick={() => setConfirm("selected")}><TrashIcon />Eliminar</button>
        <button id="btn-delete-completed" className="btn" title="Eliminar completadas" disabled={!completed} onClick={() => setConfirm("completed")}><TrashIcon check />Eliminar C.</button>
        <span className="sep" />
        <button id="btn-options" className="btn" onClick={() => setOptionsTab(0)}><GearIcon />Opciones</button>
        <span className="sep" />
        <button id="btn-queue-start" className="btn" disabled={engine.queueRunning || !queueable} onClick={() => act(call("queue.start", {}))}><Icon name="queue" className="h-4 w-4 text-[#ff2a3c]" />Iniciar cola</button>
        <button id="btn-queue-stop" className="btn" disabled={!engine.queueRunning} onClick={() => act(call("queue.stop", {}))}><Icon name="stop" className="h-4 w-4 text-[#ff2a3c]" />Detener cola</button>
      </nav>

      <div className="flex min-h-0 flex-1">
        <aside className="surface-1 flex w-60 shrink-0 flex-col overflow-auto border-r border-white/10 p-3">
          <p className="px-2 pt-1 pb-2 text-[11px] tracking-wider text-zinc-500 uppercase">Categorías</p>
          <ul className="space-y-0.5">
            {views.map((v) => (
              <li key={v.id}>
                <button data-category={v.id} aria-current={view === v.id} onClick={() => setView(v.id)}
                  className={`flex w-full items-center gap-2.5 rounded-md border-l-[3px] px-2 py-2 text-left text-[13px] transition-colors ${view === v.id ? "border-[#ff2a3c] bg-[#ff2a3c]/15 text-white" : "border-transparent text-zinc-300 hover:bg-white/5"}`}>
                  <Icon name={v.icon} className="h-4 w-4 text-[#ff2a3c]" />
                  <span className="flex-1 truncate">{v.label}</span>
                  <span className={`min-w-5 rounded px-1.5 text-center text-xs ${view === v.id ? "bg-[#ff2a3c] text-white" : "bg-white/10 text-zinc-400"}`}>{jobs.filter(v.match).length}</span>
                </button>
              </li>
            ))}
          </ul>
          <dl className="mt-auto grid grid-cols-[1fr_auto] gap-y-1.5 rounded-lg border border-white/10 bg-black/25 p-3 text-xs">
            <dt className="text-zinc-400">Motor nativo:</dt><dd className={`text-right font-semibold ${isNative ? "text-emerald-400" : "text-amber-300"}`}>● {isNative ? "Activo" : "Simulado"}</dd>
            <dt className="text-zinc-400">Proxy / Socks:</dt><dd className="text-right font-semibold">{settings.proxy.mode === "direct" ? "Directo" : settings.proxy.mode === "system" ? "Windows" : settings.proxy.mode.toUpperCase()}</dd>
            <dt className="text-zinc-400">Límite velocidad:</dt><dd className="text-right font-semibold">{settings.connection.speedLimitKBs ? `${settings.connection.speedLimitKBs} KB/s` : "Sin límite"}</dd>
          </dl>
        </aside>

        <main className="flex min-w-0 flex-1 flex-col px-4 pt-4 pb-3" onClick={() => setSelected([])}>
          <div className="mb-3 flex items-center gap-3">
            <h2 className="text-lg font-semibold">{current.label}</h2>
            <span className="rounded bg-[#ff2a3c] px-1.5 text-xs font-bold">{visible.length}</span>
            <label className="relative ml-auto w-64" onClick={(e) => e.stopPropagation()}>
              <Icon name="search" className="absolute top-2 left-2.5 h-4 w-4 text-zinc-500" />
              <input id="search-input" className="field w-full !pl-8" placeholder="Buscar archivo..." value={search} onChange={(e) => setSearch(e.target.value)} />
            </label>
          </div>
          <div className="surface-1 min-h-0 flex-1 overflow-auto rounded-lg border border-white/10">
            <table id="downloads-table" className="w-full min-w-[900px] table-fixed border-collapse text-[13px] whitespace-nowrap">
              <thead className="sticky top-0 z-10 bg-[#17171d] text-left text-zinc-400">
                <tr>{([["Nombre de Archivo", "w-[26%]"], ["Q", "w-9"], ["Tamaño", "w-20"], ["Estado", "w-[24%]"], ["Tiempo rest.", "w-22"], ["Velocidad", "w-24"], ["Fecha / Detalle", ""]] as const).map(([h, w]) => <th key={h} className={`px-3 py-2.5 font-medium ${w}`}>{h}</th>)}</tr>
              </thead>
              <tbody>
                {visible.map((j) => {
                  const p = j.status === "completed" ? 100 : percent(j.done, j.size);
                  const tone = j.status === "completed" ? "#22c55e" : j.status === "paused" ? "#f5a623" : j.status === "stopped" ? "#71717a" : "#ff2a3c";
                  return (
                    <tr key={j.id} data-id={j.id} aria-selected={selected.includes(j.id)}
                      className={`cursor-default border-t border-white/[0.07] ${selected.includes(j.id) ? "bg-[#ff2a3c]/15" : "hover:bg-white/[0.04]"}`}
                      onClick={(e) => { e.stopPropagation(); setMenu(null); select(e, j.id); }}
                      onDoubleClick={() => j.status === "completed" && act(call("jobs.open", { id: j.id }))}
                      onContextMenu={(e) => { e.preventDefault(); if (!selected.includes(j.id)) setSelected([j.id]); setMenu({ x: Math.min(e.clientX, window.innerWidth - 200), y: Math.min(e.clientY, window.innerHeight - 360) }); }}>
                      <td className="px-3 py-2.5" title={j.name}><span className="flex items-center gap-2"><Icon name={fileIcon(j)} className={`h-4 w-4 ${j.category === "music" || j.category === "compressed" ? "text-amber-400" : "text-[#ff4a59]"}`} /><span className="truncate">{j.name}</span></span></td>
                      <td className="px-3 text-zinc-400">{j.queue ? `Q${j.queue}` : "—"}</td>
                      <td className="px-3 tabular-nums">{bytes(j.size)}</td>
                      <td className="px-3">
                        <span className="flex items-center gap-2">
                          <span role="progressbar" aria-valuenow={Math.round(p)} className="h-1.5 min-w-10 flex-1 overflow-hidden rounded-full bg-white/10"><span className="block h-full rounded-full transition-[width] duration-500" style={{ width: `${p}%`, background: tone }} /></span>
                          <span className="w-11 text-right font-semibold tabular-nums" style={{ color: p ? tone : undefined }}>{pctText(p)}</span>
                          <span className="w-23 truncate text-zinc-400">{statusText[j.status]}</span>
                        </span>
                      </td>
                      <td className="px-3 text-zinc-300">{j.status === "downloading" ? duration(j.eta) : "—"}</td>
                      <td className="px-3 text-zinc-300 tabular-nums">{rowSpeed(j.speed)}</td>
                      <td className={`truncate px-3 ${j.status === "error" ? "text-[#ff6270]" : "text-zinc-400"}`} title={detailText(j)}>{date(j.createdAt)} • {detailText(j)}</td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
            {!visible.length && <p className="p-10 text-center text-sm text-zinc-500">{search ? "Ningún archivo coincide." : "No hay descargas aquí. Use “Agregar URL”."}</p>}
          </div>
        </main>
      </div>

      <footer className="surface-2 flex shrink-0 items-center gap-3 border-t border-white/10 px-4 py-2 text-xs text-zinc-300">
        <span className="h-2 w-2 rounded-full bg-[#ff2a3c]" />
        <span className="tabular-nums">{mbs(engine.stats.speed)} ({mbps(engine.stats.speed)})</span>
        <span className="text-zinc-600">|</span><span>{active} descargas activas</span>
        {engine.stats.blocked && <span className="text-amber-400">| En espera del adaptador VPN</span>}
        <span className="ml-auto">Conexiones máx: {settings.connection.maxConnections}</span>
        <span className="text-zinc-600">|</span><span>Espacio libre: {bytes(engine.stats.freeBytes)}</span>
      </footer>
    </div>
  );

  return (
    <>
      {isNative ? windowNode : (
        <div className={`preview-desktop h-screen ${maximized ? "" : "p-2 sm:p-6"}`}>
          {!hidden && <div className={`h-full overflow-x-auto ${maximized ? "" : "rounded-xl border border-[#ff2a3c]/25 shadow-2xl shadow-black"}`}><div className="h-full min-w-[900px]">{windowNode}</div></div>}
          {hidden && (
            <div className="fixed right-4 bottom-4 flex flex-col items-end gap-2">
              {trayMenu && (
                <div className="popup !static w-44 p-1">
                  {([["Abrir", () => setHidden(false)], ["Agregar URL", () => { setHidden(false); setAddUrl(""); }],
                    [engine.queueRunning ? "Detener cola" : "Iniciar cola", () => act(call(engine.queueRunning ? "queue.stop" : "queue.start", {}))],
                    ["Salir", () => location.reload()]] as [string, () => void][]).map(([l, f]) => <button key={l} className="menu-item" disabled={!boot.registered && l !== "Abrir" && l !== "Salir"} onClick={() => { setTrayMenu(false); f(); }}>{l}</button>)}
                </div>
              )}
              <button className="btn !bg-[#17171d]" title="Bandeja (simulada): clic abre, clic derecho muestra el menú" onClick={() => { setHidden(false); setTrayMenu(false); }} onContextMenu={(e) => { e.preventDefault(); setTrayMenu((m) => !m); }}>
                <img src={logo} alt="" className="h-5 w-5" />{active} activas · {mbs(engine.stats.speed)}
              </button>
            </div>
          )}
        </div>
      )}

      {menu && ids.length > 0 && (
        <div className="popup fixed w-48 p-1" style={{ left: menu.x, top: menu.y }} role="menu">
          {menuItems.map(([label, enabled, run]) => <button key={label} role="menuitem" className="menu-item" disabled={!enabled} onClick={() => { setMenu(null); run(); }}>{label}</button>)}
        </div>
      )}

      {!boot.registered && (
        <Modal title="Bienvenido a Planet Downloader">
          <form className="space-y-4 text-center" onSubmit={(e) => { e.preventDefault(); act(call("profile.register", { username }).then(bootstrap)); }}>
            <img src={logo} alt="" className="mx-auto h-24 w-24" />
            <p className="text-sm text-zinc-400">Registro único y local. No se envía a ningún servidor.</p>
            <input id="register-username" autoFocus maxLength={64} className="field w-full" placeholder="Nombre de usuario" value={username} onChange={(e) => setUsername(e.target.value)} />
            <button id="btn-register" className="btn btn-primary w-full justify-center" disabled={username.trim().length < 2}>Comenzar</button>
          </form>
        </Modal>
      )}
      {addUrl !== null && boot.registered && <AddUrl key={addUrl} initialUrl={addUrl} settings={settings} onClose={() => setAddUrl(null)} onError={(m) => toast(m, "error")} />}
      {optionsTab !== null && <Options initial={settings} initialTab={optionsTab} backdrop={boot.host.backdropMode} onSave={saveSettings} onClose={() => setOptionsTab(null)} />}
      {confirm && (
        <Modal title={confirm === "selected" ? `Eliminar ${ids.length} descarga(s)` : `Eliminar ${completed} completada(s)`} onClose={() => { setConfirm(null); setDeleteFiles(false); }}
          footer={<>
            <button className="btn" onClick={() => { setConfirm(null); setDeleteFiles(false); }}>Cancelar</button>
            <button id="btn-confirm-delete" className="btn btn-primary" onClick={() => {
              act(confirm === "selected" ? call("jobs.delete", { ids, deleteFiles }) : call("jobs.deleteCompleted", { deleteFiles }));
              setConfirm(null); setDeleteFiles(false); setSelected([]);
            }}><TrashIcon />Eliminar</button>
          </>}>
          <p className="text-sm text-zinc-300">Se quitarán de la lista y se borrarán sus archivos temporales.</p>
          <label className="mt-3 flex items-center gap-2 text-sm"><input type="checkbox" className="accent-[#ff2a3c]" checked={deleteFiles} onChange={(e) => setDeleteFiles(e.target.checked)} />Borrar también los archivos descargados</label>
        </Modal>
      )}

      <div className="pointer-events-none fixed top-4 right-4 z-50 flex w-80 flex-col gap-2" aria-live="polite">
        {toasts.map((t) => (
          <div key={t.id} className={`pointer-events-auto rounded-lg border bg-[#17171d] p-3 text-sm break-words shadow-xl ${t.level === "error" ? "border-[#ff2a3c]" : t.level === "warn" ? "border-amber-500" : "border-white/15"}`}>
            {t.text}
            <div className="mt-1 flex justify-end gap-3 text-xs">
              {t.action && <button className="font-semibold text-[#ff6270]" onClick={() => { t.action!.run(); setToasts((l) => l.filter((x) => x.id !== t.id)); }}>{t.action.label}</button>}
              <button className="text-zinc-400" onClick={() => setToasts((l) => l.filter((x) => x.id !== t.id))}>Descartar</button>
            </div>
          </div>
        ))}
      </div>
    </>
  );
}
