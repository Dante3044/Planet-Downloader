import { useEffect, type ReactNode } from "react";

const paths: Record<string, ReactNode> = {
  play: <path d="M7 5l12 7-12 7z" fill="currentColor" />,
  pause: <path d="M7 5h3.5v14H7zM13.5 5H17v14h-3.5z" fill="currentColor" />,
  stop: <rect x="6" y="6" width="12" height="12" rx="1.5" fill="currentColor" />,
  download: <path d="M12 4v11m-5-4l5 5 5-5M5 20h14" />,
  file: <path d="M6 3h8l4 4v14H6zM14 3v4h4" />,
  doc: <path d="M6 3h8l4 4v14H6zM14 3v4h4M9 12h6M9 16h6" />,
  archive: <path d="M6 3h12v18H6zM12 3v2m0 2v2m0 2v2M10.5 15h3v3h-3z" />,
  music: <><path d="M9 18V6l11-2v12" /><circle cx="6.5" cy="18" r="2.5" /><circle cx="17.5" cy="16" r="2.5" /></>,
  wave: <path d="M3 12h1M6.5 8v8M10 4v16M13.5 8v8M17 6v12M20.5 10v4" />,
  app: <path d="M3 5h18v14H3zM3 9.5h18" />,
  video: <><rect x="3" y="5" width="18" height="14" rx="3" /><path d="M10 9l5 3-5 3z" /></>,
  camera: <path d="M3 7h12v10H3zM15 10l6-3v10l-6-3" />,
  clock: <path d="M4 12a8 8 0 108-8 8 8 0 00-6 3M5 3v4h4M12 8v4l3 2" />,
  check: <><circle cx="12" cy="12" r="9" /><path d="M8 12l3 3 5-6" /></>,
  queue: <path d="M3 6h14M3 12h9M3 18h9M16 12l5 3.5-5 3.5z" />,
  search: <><circle cx="11" cy="11" r="6.5" /><path d="M16 16l4 4" /></>,
  sliders: <path d="M4 7h10m4 0h2M4 17h4m4 0h8M14 5v4M8 15v4" />,
  folder: <path d="M3 6h6l2 2h10v11H3z" />,
  min: <path d="M6 12h12" />,
  max: <path d="M7 7h10v10H7z" />,
  close: <path d="M7 7l10 10M17 7L7 17" />,
};

export function Icon({ name, className = "h-4 w-4" }: { name: string; className?: string }) {
  return (
    <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round" className={"shrink-0 " + className} aria-hidden>
      {paths[name] ?? paths.file}
    </svg>
  );
}

// Animated toolbar glyphs (hover micro-animations live in index.css).
export const PlusIcon = () => (
  <svg viewBox="0 0 24 24" className="icon-plus h-4 w-4" fill="none" stroke="currentColor" strokeWidth="2.4" strokeLinecap="round" aria-hidden>
    <path d="M12 5v14M5 12h14" />
  </svg>
);
export const TrashIcon = ({ check }: { check?: boolean }) => (
  <svg viewBox="0 0 24 24" className="icon-trash h-4 w-4 overflow-visible" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round" aria-hidden>
    <g className="trash-lid"><path d="M4 7h16M9 7V4h6v3" /></g>
    <path d="M6 7l1 13h10l1-13M10 11v5M14 11v5" />
    {check && <circle cx="18" cy="18" r="4" fill="currentColor" stroke="none" />}
  </svg>
);
export const GearIcon = () => (
  <svg viewBox="0 0 24 24" className="icon-gear h-4 w-4" fill="currentColor" aria-hidden>
    <path fillRule="evenodd" d="M10 2h4l.5 2.7 1.7.7 2.300-1.6 2.800 2.800-1.600 2.300.7 1.700 2.600.4v4l-2.700.5-.7 1.700 1.600 2.300-2.800 2.800-2.300-1.600-1.700.7L14 22h-4l-.5-2.700-1.700-.7-2.300 1.600-2.800-2.800 1.600-2.300-.7-1.700L1 13v-4l2.700-.5.7-1.700-1.6-2.3 2.800-2.800 2.300 1.6 1.700-.7zM12 8.500a3.500 3.500 0 100 7 3.500 3.500 0 000-7z" />
  </svg>
);

export function Modal({ title, onClose, children, footer, wide }: { title: string; onClose?: () => void; children: ReactNode; footer?: ReactNode; wide?: boolean }) {
  useEffect(() => {
    const key = (e: KeyboardEvent) => e.key === "Escape" && onClose?.();
    window.addEventListener("keydown", key);
    return () => window.removeEventListener("keydown", key);
  }, [onClose]);
  return (
    <div className="fixed inset-0 z-40 flex items-center justify-center bg-black/70 p-4">
      <div role="dialog" aria-modal="true" aria-label={title} className={`flex max-h-full w-full flex-col overflow-hidden rounded-xl border border-[#ff2a3c]/30 bg-[#111116] shadow-2xl shadow-red-950/60 ${wide ? "max-w-[820px]" : "max-w-lg"}`}>
        <div className="flex items-center justify-between border-b border-white/10 px-5 py-3">
          <h2 className="text-base font-semibold">{title}</h2>
          {onClose && <button className="rounded p-1 text-zinc-400 hover:bg-white/10 hover:text-white" onClick={onClose} aria-label="Cerrar"><Icon name="close" /></button>}
        </div>
        <div className="min-h-0 overflow-auto p-5">{children}</div>
        {footer && <div className="flex justify-end gap-2 border-t border-white/10 px-5 py-3">{footer}</div>}
      </div>
    </div>
  );
}
