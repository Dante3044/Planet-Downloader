import { useEffect, useState, type ReactNode } from "react";
import { call, isNative } from "../ipc/bridge";
import type { Bootstrap, Category, Methods, Settings } from "../ipc/contract";
import { Modal } from "./ui";

export const optionTabs = ["General", "Tipos de archivo", "Guardar / Categorías", "Descargas / Conexión", "Proxy / SOCKS", "VPN / Sitios"];
const nativeOnly = isNative ? undefined : "Solo en la aplicación de Windows";

function Check({ label, value, onChange, hint }: { label: string; value: boolean; onChange: (v: boolean) => void; hint?: string }) {
  return (
    <label className="flex cursor-pointer items-start gap-2.5 text-sm">
      <input type="checkbox" className="mt-0.5 h-4 w-4 accent-[#ff2a3c]" checked={value} onChange={(e) => onChange(e.target.checked)} />
      <span>{label}{hint && <span className="block text-xs text-zinc-500">{hint}</span>}</span>
    </label>
  );
}
function Text({ label, value, onChange, type = "text", disabled }: { label: string; value: string; onChange: (v: string) => void; type?: string; disabled?: boolean }) {
  return <label className="label">{label}<input type={type} disabled={disabled} className="field" value={value} onChange={(e) => onChange(e.target.value)} /></label>;
}
function Num({ label, value, onChange, min, max }: { label: string; value: number; onChange: (v: number) => void; min: number; max: number }) {
  return <label className="label">{label}<input type="number" className="field" min={min} max={max} value={value} onChange={(e) => onChange(Number(e.target.value))} /></label>;
}
const Section = ({ title, children }: { title: string; children: ReactNode }) => (
  <fieldset className="space-y-3"><legend className="mb-2 text-xs font-semibold tracking-wider text-[#ff6270] uppercase">{title}</legend>{children}</fieldset>
);

interface Props {
  initial: Settings; initialTab: number; backdrop: Bootstrap["host"]["backdropMode"];
  onSave: (s: Settings) => Promise<boolean>; onClose: () => void;
}

export default function Options({ initial, initialTab, backdrop, onSave, onClose }: Props) {
  const [s, setS] = useState<Settings>(() => structuredClone(initial));
  const [tab, setTab] = useState(initialTab);
  const [status, setStatus] = useState("");
  const [net, setNet] = useState<Methods["net.adapters"][1]>({ dialup: [], tunnels: [] });
  const set = <K extends keyof Settings>(section: K, patch: Partial<Settings[K]>) => setS((p) => ({ ...p, [section]: { ...p[section], ...patch } }));
  const refreshNet = () => call("net.adapters", {}).then(setNet).catch((e) => setStatus(e.message));
  useEffect(() => { void refreshNet(); }, []); // eslint-disable-line

  const run = (label: string, job: () => Promise<string>) => {
    setStatus(label);
    job().then(setStatus).catch((e) => setStatus("⚠ " + e.message));
  };
  const folder = (current: string, apply: (p: string) => void) => (
    <button type="button" className="btn self-end" disabled={!isNative} title={nativeOnly}
      onClick={() => call("dialog.pickFolder", { current }).then((r) => r.path && apply(r.path)).catch((e) => setStatus(e.message))}>Examinar…</button>
  );

  const g = s.general, a = s.appearance, c = s.connection, p = s.proxy, n = s.network;
  const site = (i: number, patch: Partial<Settings["network"]["sites"][number]>) => set("network", { sites: n.sites.map((x, k) => (k === i ? { ...x, ...patch } : x)) });

  return (
    <Modal title="Opciones" wide onClose={onClose} footer={<>
      <span role="status" className="mr-auto self-center text-xs break-all text-zinc-400">{status}</span>
      <button className="btn" onClick={onClose}>Cancelar</button>
      <button id="btn-options-save" className="btn btn-primary" onClick={async () => { if (await onSave(s)) onClose(); }}>Guardar</button>
    </>}>
      <div className="flex flex-wrap gap-1 border-b border-white/10 pb-3" role="tablist">
        {optionTabs.map((t, i) => (
          <button key={t} role="tab" aria-selected={tab === i} onClick={() => { setTab(i); setStatus(""); }}
            className={`rounded-md px-2 py-1.5 text-xs ${tab === i ? "bg-[#ff2a3c] text-white" : "text-zinc-300 hover:bg-white/5"}`}>{t}</button>
        ))}
      </div>
      <div className="h-[420px] space-y-6 overflow-auto pt-4 pr-1">
        {tab === 0 && (<>
          <Section title="Inicio y bandeja">
            <Check label="Iniciar con Windows" value={g.launchAtStartup} onChange={(v) => set("general", { launchAtStartup: v })} />
            <Check label="Al iniciar con Windows, quedar oculto en la bandeja" value={g.startMinimized} onChange={(v) => set("general", { startMinimized: v })} />
            <Check label="Minimizar a la bandeja" value={g.minimizeToTray} onChange={(v) => set("general", { minimizeToTray: v })} />
            <Check label="Cerrar a la bandeja (las descargas continúan)" value={g.closeToTray} onChange={(v) => set("general", { closeToTray: v })} />
            <Check label="Notificar al completar una descarga" value={g.notifyOnComplete} onChange={(v) => set("general", { notifyOnComplete: v })} />
          </Section>
          <Section title="Portapapeles y atajos globales">
            <Check label="Sugerir enlaces copiados" hint="Solo sugiere y rellena; nunca descarga ni interrumpe la reproducción." value={g.clipboardSuggest} onChange={(v) => set("general", { clipboardSuggest: v })} />
            <Check label="Activar atajos globales" value={g.hotkeysEnabled} onChange={(v) => set("general", { hotkeysEnabled: v })} />
            <div className="grid grid-cols-2 gap-3">
              <Text label="Agregar URL" disabled={!g.hotkeysEnabled} value={g.hotkeyAddUrl} onChange={(v) => set("general", { hotkeyAddUrl: v })} />
              <Text label="Mostrar / ocultar" disabled={!g.hotkeysEnabled} value={g.hotkeyToggle} onChange={(v) => set("general", { hotkeyToggle: v })} />
            </div>
          </Section>
          <Section title="Apariencia">
            <Check label="Ventana semitransparente" hint={`Modo actual: ${backdrop === "backdrop" ? "material DWM (texto opaco)" : backdrop === "layered" ? "alfa de ventana (mínimo 88 %)" : "opaco"}`} value={a.translucency} onChange={(v) => set("appearance", { translucency: v })} />
            <label className="label">Opacidad de superficies: {a.opacity}%<input type="range" min={60} max={100} disabled={!a.translucency} value={a.opacity} className="accent-[#ff2a3c]" onChange={(e) => set("appearance", { opacity: Number(e.target.value) })} /></label>
            <div className="grid grid-cols-2 gap-3">
              <label className="label">Material (Windows 11 22H2+)<select className="field" disabled={!a.translucency} value={a.backdrop} onChange={(e) => set("appearance", { backdrop: e.target.value as "acrylic" })}><option value="acrylic">Acrylic</option><option value="mica">Mica</option></select></label>
              <label className="label">Unidad del indicador en vivo<select className="field" value={a.speedUnit} onChange={(e) => set("appearance", { speedUnit: e.target.value as "mbps" })}><option value="mbps">Mbps</option><option value="mbs">MB/s</option></select></label>
            </div>
          </Section>
        </>)}

        {tab === 1 && (
          <Section title="Extensiones por categoría (separadas por espacios)">
            {([["compressed", "Comprimido"], ["documents", "Documentos"], ["music", "Música"], ["programs", "Programas"], ["video", "Vídeo"], ["mediaHosts", "Sitios analizados con yt-dlp"]] as const).map(([k, l]) => (
              <label key={k} className="label">{l}<textarea rows={k === "mediaHosts" ? 3 : 1} className="field" value={s.fileTypes[k]} onChange={(e) => set("fileTypes", { [k]: e.target.value })} /></label>
            ))}
          </Section>
        )}

        {tab === 2 && (<>
          <Section title="Carpetas">
            <div className="flex gap-2"><div className="flex-1"><Text label="Carpeta base" value={s.save.baseDir} onChange={(v) => set("save", { baseDir: v })} /></div>{folder(s.save.baseDir, (v) => set("save", { baseDir: v }))}</div>
            <div className="flex gap-2"><div className="flex-1"><Text label="Carpeta temporal" value={s.save.tempDir} onChange={(v) => set("save", { tempDir: v })} /></div>{folder(s.save.tempDir, (v) => set("save", { tempDir: v }))}</div>
            <label className="label">Si el archivo ya existe<select className="field" value={s.save.conflict} onChange={(e) => set("save", { conflict: e.target.value as "rename" })}><option value="rename">Renombrar (nombre (2))</option><option value="overwrite">Sobrescribir</option></select></label>
          </Section>
          <Section title="Subcarpeta o ruta absoluta por categoría">
            {([["general", "General"], ["compressed", "Comprimido"], ["documents", "Documentos"], ["music", "Música"], ["programs", "Programas"], ["video", "Vídeo"]] as [Category, string][]).map(([k, l]) => (
              <div key={k} className="flex gap-2"><div className="flex-1"><Text label={l} value={s.save.folders[k]} onChange={(v) => set("save", { folders: { ...s.save.folders, [k]: v } })} /></div>{folder(s.save.folders[k] || s.save.baseDir, (v) => set("save", { folders: { ...s.save.folders, [k]: v } }))}</div>
            ))}
          </Section>
        </>)}

        {tab === 3 && (<>
          <Section title="Motor de descarga">
            <div className="grid grid-cols-2 gap-3">
              <Num label="Conexiones por archivo (1–32)" min={1} max={32} value={c.maxConnections} onChange={(v) => set("connection", { maxConnections: v })} />
              <Num label="Segmento mínimo (KB)" min={64} max={102400} value={c.minSegmentKB} onChange={(v) => set("connection", { minSegmentKB: v })} />
              <Num label="Descargas simultáneas" min={1} max={10} value={c.maxConcurrent} onChange={(v) => set("connection", { maxConcurrent: v })} />
              <Num label="Límite global KB/s (0 = sin límite)" min={0} max={10000000} value={c.speedLimitKBs} onChange={(v) => set("connection", { speedLimitKBs: v })} />
              <Num label="Reintentos" min={0} max={20} value={c.retries} onChange={(v) => set("connection", { retries: v })} />
              <Num label="Espera entre reintentos (s)" min={0} max={120} value={c.retryDelaySec} onChange={(v) => set("connection", { retryDelaySec: v })} />
              <Num label="Tiempo de conexión (s)" min={5} max={120} value={c.connectTimeoutSec} onChange={(v) => set("connection", { connectTimeoutSec: v })} />
              <Text label="User-Agent" value={c.userAgent} onChange={(v) => set("connection", { userAgent: v })} />
            </div>
          </Section>
          <Section title="Herramientas multimedia (vacío = carpeta tools o PATH)">
            <Text label="Ruta de yt-dlp" value={c.ytDlpPath} onChange={(v) => set("connection", { ytDlpPath: v })} />
            <Text label="Ruta de ffmpeg" value={c.ffmpegPath} onChange={(v) => set("connection", { ffmpegPath: v })} />
            <button type="button" className="btn" disabled={!isNative} title={nativeOnly} onClick={() => run("Comprobando…", async () => {
              const t = await call("tools.status", {});
              return Object.entries(t).map(([k, v]) => `${v.found ? "✓" : "✗"} ${k}${v.found ? " " + v.version.slice(0, 24) : ""}`).join(" · ");
            })}>Comprobar herramientas guardadas</button>
          </Section>
        </>)}

        {tab === 4 && (
          <Section title="Proxy (libcurl y yt-dlp)">
            <label className="label">Modo<select className="field" value={p.mode} onChange={(e) => set("proxy", { mode: e.target.value as Settings["proxy"]["mode"] })}>
              <option value="direct">Conexión directa</option><option value="system">Proxy de Windows (incluye PAC)</option><option value="http">HTTP</option>
              <option value="socks4">SOCKS4</option><option value="socks4a">SOCKS4a (DNS remoto)</option><option value="socks5">SOCKS5</option><option value="socks5h">SOCKS5h (DNS remoto)</option>
            </select></label>
            {!["direct", "system"].includes(p.mode) && (<>
              <div className="grid grid-cols-[1fr_110px] gap-3">
                <Text label="Servidor" value={p.host} onChange={(v) => set("proxy", { host: v })} />
                <Num label="Puerto" min={1} max={65535} value={p.port} onChange={(v) => set("proxy", { port: v })} />
              </div>
              <div className="grid grid-cols-2 gap-3">
                <Text label="Usuario" value={p.username} onChange={(v) => set("proxy", { username: v })} />
                <Text label="Contraseña (cifrada con DPAPI)" type="password" disabled={p.mode.startsWith("socks4")} value={p.password} onChange={(v) => set("proxy", { password: v })} />
              </div>
            </>)}
            <Text label="Sin proxy para (separado por comas)" value={p.bypass} onChange={(v) => set("proxy", { bypass: v })} />
            <Text label="URL de prueba" value={p.testUrl} onChange={(v) => set("proxy", { testUrl: v })} />
            <button type="button" className="btn" disabled={!isNative} title={nativeOnly} onClick={() => run("Probando…", async () => {
              const r = await call("proxy.test", { proxy: p });
              return `✓ Conexión correcta en ${r.ms} ms`;
            })}>Probar conexión</button>
          </Section>
        )}

        {tab === 5 && (<>
          <Section title="Acceso telefónico de Windows (RAS)">
            <Check label="Marcar antes de iniciar la cola" value={n.dialupEnabled} onChange={(v) => set("network", { dialupEnabled: v })} />
            <label className="label">Conexión<select className="field" value={n.dialupEntry} onChange={(e) => set("network", { dialupEntry: e.target.value })}>
              <option value="">{net.dialup.length ? "Seleccione…" : "No hay conexiones RAS en este equipo"}</option>
              {[...new Set([...net.dialup, n.dialupEntry].filter(Boolean))].map((d) => <option key={d}>{d}</option>)}
            </select></label>
            <Check label="Colgar al terminar la cola" value={n.dialupHangup} onChange={(v) => set("network", { dialupHangup: v })} />
            <div className="flex gap-2">
              <button type="button" className="btn" disabled={!isNative || !n.dialupEntry} title={nativeOnly} onClick={() => run("Marcando…", async () => { await call("dialup.connect", { entry: n.dialupEntry }); return "✓ Conectado"; })}>Conectar</button>
              <button type="button" className="btn" disabled={!isNative} title={nativeOnly} onClick={() => run("Colgando…", async () => { await call("dialup.disconnect", {}); return "Desconectado"; })}>Desconectar</button>
            </div>
          </Section>
          <Section title="VPN modernas">
            <p className="rounded-lg border border-amber-500/30 bg-amber-500/10 p-3 text-xs text-amber-200">WireGuard, OpenVPN y las apps comerciales no se pueden marcar desde aquí: conéctelas en su propia app y el tráfico seguirá las rutas de Windows. La opción inferior solo pausa descargas si el adaptador cae; no es un cortafuegos ni un “kill switch”.</p>
            <div className="flex gap-2">
              <label className="label flex-1">Descargar solo si está activo este adaptador<select className="field" value={n.requiredAdapter} onChange={(e) => set("network", { requiredAdapter: e.target.value })}>
                <option value="">Sin requisito</option>
                {[...new Set([...net.tunnels.map((t) => t.name), n.requiredAdapter].filter(Boolean))].map((name) => <option key={name} value={name}>{name} {net.tunnels.find((t) => t.name === name)?.up ? "(activo)" : "(inactivo)"}</option>)}
              </select></label>
              <button type="button" className="btn self-end" onClick={() => void refreshNet()}>Actualizar</button>
            </div>
          </Section>
          <Section title="Sesiones de sitios">
            <p className="text-xs text-zinc-500">Usuario/contraseña HTTP o FTP, o un archivo cookies.txt (formato Netscape) para sitios con inicio de sesión.</p>
            {n.sites.map((x, i) => (
              <div key={i} className="grid grid-cols-2 gap-2 rounded-lg border border-white/10 p-3">
                <Text label="Dominio" value={x.host} onChange={(v) => site(i, { host: v })} />
                <Text label="Usuario" value={x.username} onChange={(v) => site(i, { username: v })} />
                <Text label="Contraseña" type="password" value={x.password} onChange={(v) => site(i, { password: v })} />
                <Text label="Archivo de cookies" value={x.cookiesFile} onChange={(v) => site(i, { cookiesFile: v })} />
                <button type="button" className="btn" disabled={!isNative} title={nativeOnly} onClick={() => call("dialog.pickFile", {}).then((r) => r.path && site(i, { cookiesFile: r.path })).catch((e) => setStatus(e.message))}>Elegir cookies.txt…</button>
                <button type="button" className="btn" onClick={() => set("network", { sites: n.sites.filter((_, k) => k !== i) })}>Quitar sitio</button>
              </div>
            ))}
            <button type="button" className="btn" onClick={() => set("network", { sites: [...n.sites, { host: "", username: "", password: "", cookiesFile: "" }] })}>+ Añadir sitio</button>
          </Section>
        </>)}
      </div>
    </Modal>
  );
}
