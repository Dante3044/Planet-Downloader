import type { Events, Methods } from "./contract";
import { previewTransport } from "./preview";

export interface Transport {
  post(message: string): void;
  listen(handler: (message: string) => void): void;
}
type WebViewHost = {
  postMessage(m: string): void;
  addEventListener(type: "message", fn: (e: { data: string }) => void): void;
};
const webview = (window as unknown as { chrome?: { webview?: WebViewHost } }).chrome?.webview;
export const isNative = !!webview;

const transport: Transport = webview
  ? { post: (m) => webview.postMessage(m), listen: (h) => webview.addEventListener("message", (e) => h(e.data)) }
  : previewTransport;

let nextId = 1;
const pending = new Map<number, { resolve: (v: never) => void; reject: (e: Error) => void }>();
const listeners = new Map<string, Set<(data: never) => void>>();

transport.listen((raw) => {
  const msg = JSON.parse(raw);
  if (msg.event) {
    listeners.get(msg.event)?.forEach((fn) => fn(msg.data as never));
    return;
  }
  const p = pending.get(msg.id);
  if (!p) return;
  pending.delete(msg.id);
  if (msg.ok) p.resolve(msg.result as never);
  else p.reject(new Error(msg.error?.message ?? "Error desconocido"));
});

export function call<M extends keyof Methods>(method: M, params: Methods[M][0]): Promise<Methods[M][1]> {
  const id = nextId++;
  return new Promise((resolve, reject) => {
    pending.set(id, { resolve, reject });
    transport.post(JSON.stringify({ v: 1, id, method, params }));
  });
}

export function on<E extends keyof Events>(event: E, fn: (data: Events[E]) => void): () => void {
  const set = listeners.get(event) ?? new Set();
  listeners.set(event, set);
  set.add(fn as (d: never) => void);
  return () => void set.delete(fn as (d: never) => void);
}
