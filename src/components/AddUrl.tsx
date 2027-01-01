import { useEffect, useRef, useState } from "react";
import { call, isNative } from "../ipc/bridge";
import type { MediaInfo, Settings } from "../ipc/contract";
import { bytes, duration } from "./format";
import { Modal } from "./ui";

const categories = [["general", "General"], ["compressed", "Comprimido"], ["documents", "Documentos"], ["music", "Música"], ["programs", "Programas"], ["video", "Vídeo"]];

export default function AddUrl({ initialUrl, settings, onClose, onError }: { initialUrl: string; settings: Settings; onClose: () => void; onError: (m: string) => void }) {
  const [url, setUrl] = useState(initialUrl);
  const [info, setInfo] = useState<MediaInfo | null>(null);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState("");
  const [name, setName] = useState("");
  const [category, setCategory] = useState("");
  const [queue, setQueue] = useState(0);
  const [mode, setMode] = useState<"video" | "audio">("video");
  const [height, setHeight] = useState(1080);
  const [container, setContainer] = useState("mp4");
  const [audio, setAudio] = useState("mp3");
  const request = useRef(0);

  async function inspect(target: string) {
    const mine = ++request.current; // a newer URL invalidates older answers
    setBusy(true); setError(""); setInfo(null);
    try {
      const r = await call("jobs.inspect", { url: target.trim() });
      if (mine !== request.current) return;
      setInfo(r);
      if (r.kind === "direct") { setName(r.filename); setCategory(r.category); }
      else {
        setName(r.title); setCategory("");
        setMode(r.hasVideo ? "video" : "audio");
        setHeight(r.videoHeights[0] ?? 2160);
      }
    } catch (e) {
      if (mine === request.current) setError((e as Error).message);
    } finally {
      if (mine === request.current) setBusy(false);
    }
  }
  useEffect(() => { if (initialUrl) void inspect(initialUrl); }, [initialUrl]); // eslint-disable-line

  async function add(startNow: boolean) {
    if (!info) return;
    try {
      await call("jobs.add", info.kind === "direct"
        ? { url: info.url, kind: "direct", filename: name, category, queue, startNow, size: info.size }
        : { url: info.url, kind: "media", filename: name, category, queue, startNow, mode, height, container, audioFormat: audio });
      onClose();
    } catch (e) { onError((e as Error).message); }
  }

  return (
    <Modal title="Agregar URL" onClose={onClose} wide footer={<>
      <button className="btn" onClick={onClose}>Cancelar</button>
      <button id="btn-add-later" className="btn" disabled={!info} onClick={() => add(false)}>Añadir sin iniciar</button>
      <button id="btn-download-now" className="btn btn-primary" disabled={!info} onClick={() => add(true)}>Descargar ahora</button>
    </>}>
      <form className="flex gap-2" onSubmit={(e) => { e.preventDefault(); void inspect(url); }}>
        <input id="url-input" autoFocus className="field flex-1" placeholder="https://… enlace directo o de vídeo" value={url}
          onChange={(e) => { setUrl(e.target.value); setInfo(null); setError(""); request.current++; setBusy(false); }}
          onPaste={(e) => { const t = e.clipboardData.getData("text").trim(); if (/^(https?|ftps?):\/\/\S+$/i.test(t)) { e.preventDefault(); setUrl(t); void inspect(t); } }} />
        <button className="btn btn-primary" disabled={busy || !url.trim()}>{busy ? "Analizando…" : "Analizar"}</button>
      </form>
      {error && <p role="alert" className="mt-3 text-sm break-words text-[#ff6270]">{error}</p>}
      {busy && <div className="mt-4 h-1 overflow-hidden rounded bg-white/10"><div className="h-full w-1/3 animate-pulse bg-[#ff2a3c]" /></div>}

      {info?.kind === "direct" && (
        <div className="mt-4 space-y-3">
          {info.warning && <p className="text-sm text-amber-400">{info.warning}</p>}
          <label className="label">Nombre del archivo<input className="field" value={name} onChange={(e) => setName(e.target.value)} /></label>
          <p className="text-sm text-zinc-400">Tamaño: {bytes(info.size)} · {info.resumable ? `admite reanudación y hasta ${settings.connection.maxConnections} conexiones` : "una sola conexión, sin reanudación"}</p>
        </div>
      )}
      {info?.kind === "media" && (
        <div id="media-preview" className="mt-4 grid gap-4 sm:grid-cols-[220px_1fr]">
          <div>
            <div className="flex aspect-video items-center justify-center overflow-hidden rounded-lg border border-white/10 bg-gradient-to-br from-[#3a0b12] to-[#0a0a0d] text-xs text-zinc-500">
              {info.thumbnail ? <img src={info.thumbnail} alt="" className="h-full w-full object-cover" /> : "Sin miniatura"}
            </div>
            <p className="mt-2 text-sm font-medium">{info.title}</p>
            <p className="text-xs text-zinc-400">{info.uploader} · {duration(info.duration || -1)}</p>
          </div>
          <div className="space-y-3">
            <div className="flex gap-1 rounded-lg bg-black/40 p-1">
              {(["video", "audio"] as const).map((m) => (
                <button key={m} disabled={m === "video" ? !info.hasVideo : !info.audioFormats.length} onClick={() => setMode(m)}
                  className={`flex-1 rounded-md py-1.5 text-sm disabled:opacity-40 ${mode === m ? "bg-[#ff2a3c] text-white" : "text-zinc-300 hover:bg-white/5"}`}>
                  {m === "video" ? "Vídeo" : "Solo audio"}
                </button>
              ))}
            </div>
            {mode === "video" ? (<>
              <div className="flex flex-wrap gap-2">
                {!info.videoHeights.length && <span className="text-xs text-zinc-400">El sitio no informa resoluciones: se descargará la mejor disponible (máx. 4K).</span>}
                {info.videoHeights.map((h) => (
                  <button key={h} className={`chip ${height === h ? "chip-on" : ""}`} onClick={() => setHeight(h)}>{h}p{h >= 2160 ? " 4K" : ""}</button>
                ))}
              </div>
              <label className="label">Contenedor (unión con ffmpeg)
                <select className="field" value={container} onChange={(e) => setContainer(e.target.value)}><option value="mp4">MP4</option><option value="mkv">MKV</option></select>
              </label>
            </>) : (<>
              <div className="flex gap-2">
                {info.audioFormats.map((f) => <button key={f} className={`chip ${audio === f ? "chip-on" : ""}`} onClick={() => setAudio(f)}>{f.toUpperCase()}</button>)}
              </div>
              {audio !== "mp3" && <p className="text-xs text-zinc-400">{audio.toUpperCase()} no recupera calidad: la fuente en línea suele ser AAC/Opus con pérdida.</p>}
            </>)}
          </div>
        </div>
      )}
      {info && (
        <div className="mt-4 grid grid-cols-2 gap-3">
          <label className="label">Categoría
            <select className="field" value={category} onChange={(e) => setCategory(e.target.value)}>
              {info.kind === "media" && <option value="">Automática ({mode === "audio" ? "Música" : "Vídeo"})</option>}
              {categories.map(([v, t]) => <option key={v} value={v}>{t}</option>)}
            </select>
          </label>
          <label className="label">Cola
            <select className="field" value={queue} onChange={(e) => setQueue(Number(e.target.value))}><option value={0}>Sin cola</option><option value={1}>Q1</option><option value={2}>Q2</option></select>
          </label>
        </div>
      )}
      {!isNative && <p className="mt-3 text-xs text-zinc-500">Vista previa del navegador: la detección y la descarga se simulan.</p>}
    </Modal>
  );
}
