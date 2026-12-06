// 뒤쪽(Rust) 부르기: 앱 = Tauri 명령 `call` 하나, 원격 = 서버(`Bamgyeol --server`, server.rs)에 HTTP.
// 개발 서버(npm run dev)에서 화면만 볼 때는 mock.ts 가 흉내 냄.
import { invoke as tauriInvoke } from "@tauri-apps/api/core";
import { listen as tauriListen } from "@tauri-apps/api/event";
import { t } from "./i18n";

export const IN_TAURI = "__TAURI_INTERNALS__" in window;
/** 다른 기기 브라우저로 서버에 붙은 화면(파일은 서버 드라이브의 것) */
export const REMOTE = !IN_TAURI && !import.meta.env.DEV;

type Mock = typeof import("./mock");
let mock: Promise<Mock> | null = null;
const getMock = () => (mock ??= import("./mock"));

// 서버가 이 머리글 없는 /api 요청은 안 받음(다른 웹 페이지가 몰래 보내는 것 막기)
const API_HEAD = { "X-Bamgyeol": "1" };

async function remoteCall<T>(cmd: string, args?: Record<string, unknown>): Promise<T> {
  let r: Response;
  try {
    r = await fetch(`/api/call/${cmd}`, { method: "POST", headers: API_HEAD, body: JSON.stringify(args ?? {}) });
  } catch {
    throw t("서버에 연결할 수 없어요", "Can't connect to the server");
  }
  if (!r.ok) throw await r.text(); // 앱처럼 오류는 글 그대로
  return (r.headers.get("Content-Type")?.startsWith("application/json") ? r.json() : r.arrayBuffer()) as Promise<T>;
}

export async function invoke<T>(cmd: string, args?: Record<string, unknown>): Promise<T> {
  if (IN_TAURI) return tauriInvoke<T>("call", { cmd, args: args ?? {} });
  if (REMOTE) return remoteCall<T>(cmd, args);
  return (await getMock()).invoke(cmd, args) as Promise<T>;
}

// 원격 소식: 서버에 "since 뒤 소식" 을 계속 물음(새 소식이 올 때까지 서버가 붙잡아 둠)
const subs = new Map<string, Set<(p: unknown) => void>>();
let polling = false;
async function poll() {
  let since: number | null = null;
  for (;;) {
    try {
      const r = await fetch(`/api/events${since === null ? "" : `?since=${since}`}`, { headers: API_HEAD });
      if (!r.ok) throw new Error(String(r.status));
      const j: { last: number; ev: { ev: string; p: unknown }[] } = await r.json();
      since = j.last;
      for (const e of j.ev) subs.get(e.ev)?.forEach(f => f(e.p));
    } catch {
      await new Promise(ok => setTimeout(ok, 2000)); // 서버가 꺼졌거나 다시 켜는 중
    }
  }
}

export async function listen<T>(ev: string, f: (p: T) => void): Promise<() => void> {
  if (IN_TAURI) return tauriListen<T>(ev, e => f(e.payload));
  if (REMOTE) {
    const g = f as (p: unknown) => void;
    if (!subs.has(ev)) subs.set(ev, new Set());
    subs.get(ev)!.add(g);
    if (!polling) {
      polling = true;
      poll();
    }
    return () => {
      subs.get(ev)?.delete(g);
    };
  }
  return (await getMock()).listen(ev, f as (p: unknown) => void);
}

/** 원격 고르기 창(ServerPicker.tsx 가 맡음): 서버 드라이브에서 폴더·파일 고르기, save = 폴더 + 이름 */
export type PickReq = { mode: "dir" | "file" | "save"; exts?: string[]; name?: string; title: string };
let picker: ((r: PickReq) => Promise<string | null>) | null = null;
export const setPicker = (f: typeof picker) => {
  picker = f;
};
const remotePick = (r: PickReq) => (picker ? picker(r) : Promise.resolve(null));

export type Info = {
  path: string;
  name: string;
  kind: "video" | "photo" | "raw";
  width: number;
  height: number;
  frames: number;
  fps: number;
  bits: number;
  primaries: string;
  transfer: string;
  matrix: string;
  format: string;
  untagged: string[];
};
// fast = 빠른 미리보기 배수(4K 넘는 원본은 이만큼 줄여 계산, 1 = 원래 크기 그대로)
// full = "밝기 먼저 훑기" 끝(그전엔 means·g·thumb_ks 가 빔 — 미리보기 깜빡임은 보는 장 근처로 잰 것)
export type FlickerData = {
  means: number[];
  g: number[];
  gy: number;
  gx: number;
  moves: boolean;
  has_sky: boolean;
  sky_edited: boolean;
  thumb_ks: number[];
  fast: number;
  full: boolean;
};
export type FullScanEv = { gen: number; step: "luma" | "done" | "error"; done?: number; total?: number; text?: string; flicker?: FlickerData };
export type ScanEv = {
  gen: number;
  step: "pic" | "luma" | "sky" | "flicker" | "ready" | "error";
  done?: number;
  total?: number;
  text?: string;
  flicker?: FlickerData;
};
export type SchemaKey = {
  key: string;
  type: "bool" | "int" | "float" | "choice" | "triple";
  default: unknown;
  min?: number;
  max?: number;
  choices?: string[];
  rule?: string;
};
export type SysInfo = { memory_gb: number; gpu: boolean; cpus: number; renderer: string; renderer_ok: boolean; os: string };
export type Settings = Record<string, unknown>;

export type Job = {
  id: number;
  name: string;
  src: string;
  out: string;
  dest?: string | null;
  settings: Settings;
  summary: string;
  format?: string | null;
  mem_gb?: number | null;
  workers?: number | null;
  strip_from?: number | null;
  threads?: number | null;
  start?: number | null;
  count?: number | null;
  kind?: "test" | "speed" | null;
  lumas?: string | null; // 밝기 먼저 훑기 해 둔 밝기 파일(렌더가 다시 안 훑음)
  sky?: string | null; // 준비 탭에서 고친 하늘 본 파일(뒤쪽이 작업 넣을 때 붙임)
  video?: "prores" | "hevc" | "h264" | null;
  video_bits?: number | null;
  trails?: string | null;
  noise?: string | null;
  trails_gap?: boolean | null;
  video_only?: boolean;
  photo_color?: string | null;
  photo_tone?: string | null;
  photo_bits?: number | null;
  video_color?: string | null;
  video_tone?: string | null; // vn-render --video-color·--video-tone
  video_profile?: string | null;
  video_crf?: number | null; // --video-profile·--video-crf
  state: "wait" | "run" | "paused" | "done" | "failed";
  progress: Record<string, unknown>;
  message: string;
  output?: string | null;
};

const u32 = (b: ArrayBuffer, i: number) => new DataView(b).getUint32(i * 4, true);

/** SDR = RGBA 8비트, HDR = RGBA 반정밀 실수(P3 확장, 한 점 8바이트), avif = HDR AVIF 파일(data 빔). cover = 그림이 덮는 장 좌표 영역(빠른 미리보기면 요청과 조금 다름) */
export type Pix = { w: number; h: number; data: Uint8ClampedArray; hdr: boolean; avif?: Blob; cover: { x: number; y: number; w: number; h: number } };

/** 자동 시험용: 미리보기 요청마다 걸린 시간 */
export const regionLog: { ms: number; orig: boolean; w: number; h: number; rough?: boolean; err?: string }[] = [];

// 그림 나르는 길(뒤쪽이 정함): 맥 = raw 응답, 윈도우 = 로컬 WebSocket(기술 시험: 윈도우 raw 가 5~10배 느림)
type WsLink = { send: (req: Record<string, unknown>) => Promise<ArrayBuffer> };
let linkP: Promise<WsLink | null> | null = null;
type Waiter = { resolve: (b: ArrayBuffer) => void; reject: (e: Error) => void; buf?: Uint8Array; got: number };

/** 맨 앞 요청의 응답 받기: 머리 글(길이·오류) → 이진 조각을 길이만큼 모아 넘김 */
const receive = (waiting: Waiter[]) => (e: MessageEvent) => {
  const w = waiting[0];
  if (!w) return;
  if (typeof e.data === "string") {
    const h = JSON.parse(e.data);
    if (h.err) {
      waiting.shift();
      w.reject(new Error(h.err));
      return;
    }
    w.buf = new Uint8Array(h.len);
    w.got = 0;
    if (h.len === 0) {
      waiting.shift();
      w.resolve(w.buf.buffer as ArrayBuffer);
    }
    return;
  }
  const c = new Uint8Array(e.data as ArrayBuffer);
  w.buf!.set(c, w.got);
  w.got += c.length;
  if (w.got >= w.buf!.length) {
    waiting.shift();
    w.resolve(w.buf!.buffer as ArrayBuffer);
  }
};

function wsLink(): Promise<WsLink | null> {
  return (linkP ??= (async () => {
    if (!IN_TAURI) return null;
    const tr = await invoke<{ kind: string; port?: number; token?: string }>("transport");
    if (tr.kind !== "ws") return null;
    const ws = new WebSocket(`ws://127.0.0.1:${tr.port}`);
    ws.binaryType = "arraybuffer";
    // 요청은 차례로 처리됨 → 받는 쪽도 차례로(머리 글 → 이진 조각들)
    const waiting: Waiter[] = [];
    ws.onmessage = receive(waiting);
    ws.onclose = () => {
      linkP = null; // 다음 요청 때 다시 연결
      while (waiting.length) waiting.shift()!.reject(new Error(t("미리보기 연결이 끊겼어요", "Lost the preview connection")));
    };
    await new Promise((ok, fail) => {
      ws.onopen = ok;
      ws.onerror = fail;
    });
    let id = 0;
    return {
      send: req =>
        new Promise((resolve, reject) => {
          waiting.push({ resolve, reject, got: 0 });
          ws.send(JSON.stringify({ ...req, token: tr.token, id: ++id }));
        }),
    };
  })());
}

export async function region(p: {
  t: number;
  x: number;
  y: number;
  w: number;
  h: number;
  down: number;
  settings: Settings | null;
  hdr: boolean;
  full: boolean;
  rough?: boolean;
  avif?: boolean;
}): Promise<Pix> {
  const t0 = performance.now();
  let b: ArrayBuffer;
  try {
    const link = await wsLink();
    b = link ? await link.send(p) : await invoke<ArrayBuffer>("preview_region", p);
  } catch (e) {
    regionLog.push({ ms: performance.now() - t0, orig: !p.settings, w: 0, h: 0, err: String(e) });
    throw e;
  }
  regionLog.push({ ms: performance.now() - t0, orig: !p.settings, w: p.w / p.down, h: p.h / p.down, rough: p.rough });
  const h = u32(b, 0),
    w = u32(b, 1);
  const cover = { x: u32(b, 2), y: u32(b, 3), w: u32(b, 4), h: u32(b, 5) };
  if (p.hdr && p.avif) return { h, w, data: new Uint8ClampedArray(0), hdr: true, avif: new Blob([b.slice(24)], { type: "image/avif" }), cover };
  return { h, w, data: new Uint8ClampedArray(b, 24, w * h * (p.hdr ? 8 : 4)), hdr: p.hdr, cover };
}

/** 자동 시험용: 지금 쓰는 그림 길 */
export const transportKind = async () => (REMOTE ? "원격 HTTP" : (await wsLink()) ? "WebSocket" : "raw 응답");

export async function thumbs(): Promise<Thumbs> {
  const b = await invoke<ArrayBuffer>("thumbs");
  const n = u32(b, 0),
    th = u32(b, 1),
    tw = u32(b, 2);
  const ks = Array.from(new Uint32Array(b.slice(12 + n * th * tw * 3)));
  return { n, th, tw, rgb: new Uint8Array(b, 12, n * th * tw * 3), ks };
}

/** 열기 화면 큰 그림(가운데 장, SDR RGB) */
export type Pic = { h: number; w: number; rgb: Uint8Array };
export async function openPic(gen: number): Promise<Pic> {
  const b = await invoke<ArrayBuffer>("open_pic", { gen });
  return { h: u32(b, 0), w: u32(b, 1), rgb: new Uint8Array(b, 8) };
}

export async function skyOverlay(w: number): Promise<{ h: number; w: number; v: Uint8Array }> {
  const b = await invoke<ArrayBuffer>("sky_overlay", { w });
  return { h: u32(b, 0), w: u32(b, 1), v: new Uint8Array(b, 8) };
}

/** 노이즈 자동으로 재는 곳: 8×8 화소 칸마다 1 = 잼(밝기 구간마다 가장 고른 20%), 장 t 를 settings 로 겹친 것 */
export async function noiseSpots(t: number, settings: Settings): Promise<{ h: number; w: number; v: Uint8Array }> {
  const b = await invoke<ArrayBuffer>("noise_spots", { t, settings });
  return { h: u32(b, 0), w: u32(b, 1), v: new Uint8Array(b, 8) };
}

export type SkyHist = { edited: boolean; undo: number; redo: number; motion_t?: number | null; measured?: boolean }; // 고쳤나, 되돌리기·다시 하기 남은 수, 하늘 움직임 잰 장
/** 준비 탭 붓: 자국 [x, y, 반지름(장 좌표), 1 하늘 / 0 땅] */
export const skyPaint = (dabs: [number, number, number, number][]) => invoke<SkyHist>("sky_paint", { dabs });
export const skyHist = () => invoke<SkyHist>("sky_hist");
export const skyUndo = (redo: boolean) => invoke<SkyHist>("sky_undo", { redo });
/** 하늘 본 다시 찾기: t = 이 장 보고 다시 칠하기 / null = 처음 자동 칠로(3/4·1/4·1/2 지점 비교) */
export const skyFind = (t: number | null) => invoke<SkyHist>("sky_find", { t });
export const skyMotion = (t: number) => invoke<SkyHist>("sky_motion", { t }); // 하늘 움직임 한 번 재기(sky_hold)

/** 결과 그림(JPG)·미리보기 영상(MP4) → 화면에서 쓸 주소 */
export async function fileUrl(path: string): Promise<string> {
  const b = await invoke<ArrayBuffer>("read_jpg", { path });
  return URL.createObjectURL(new Blob([b], { type: path.endsWith(".mp4") ? "video/mp4" : "image/jpeg" }));
}

export type Thumbs = { n: number; th: number; tw: number; rgb: Uint8Array; ks: number[] };

/** 장면 줄 그림 i 를 캔버스에 */
export function drawThumb(ctx: CanvasRenderingContext2D, T: Thumbs, i: number, dx: number, dy: number, dw: number, dh: number) {
  const n = T.th * T.tw;
  const img = new ImageData(T.tw, T.th);
  for (let p = 0; p < n; p++) {
    img.data[p * 4] = T.rgb[(i * n + p) * 3];
    img.data[p * 4 + 1] = T.rgb[(i * n + p) * 3 + 1];
    img.data[p * 4 + 2] = T.rgb[(i * n + p) * 3 + 2];
    img.data[p * 4 + 3] = 255;
  }
  const c = new OffscreenCanvas(T.tw, T.th);
  c.getContext("2d")!.putImageData(img, 0, 0);
  ctx.drawImage(c, dx, dy, dw, dh);
}

const VIDEO_EXTS = ["mov", "mp4", "mkv", "m4v", "mxf", "avi"];

/** 파일·폴더 고르기 창 */
export async function pick(directory: boolean): Promise<string | null> {
  if (REMOTE)
    return remotePick(
      directory
        ? { mode: "dir", title: t("폴더 고르기", "Choose a folder") }
        : { mode: "file", exts: VIDEO_EXTS, title: t("영상 파일 고르기", "Choose a video file") },
    );
  if (!IN_TAURI) return directory ? "/예시/사진 묶음" : "/예시/청량산 고정 타임랩스.mov";
  const { open } = await import("@tauri-apps/plugin-dialog");
  const r = await open({ directory, multiple: false, filters: directory ? undefined : [{ name: t("영상", "Video"), extensions: VIDEO_EXTS }] });
  return typeof r === "string" ? r : null;
}

/** 창에 파일을 끌어 놓을 때(over = 위에 있음) */
export async function onDrop(f: (paths: string[] | null, over: boolean) => void): Promise<() => void> {
  if (!IN_TAURI) return () => {};
  const { getCurrentWebview } = await import("@tauri-apps/api/webview");
  return getCurrentWebview().onDragDropEvent(e => {
    const p = e.payload;
    if (p.type === "drop") f(p.paths, false);
    else if (p.type === "leave") f(null, false);
    else f(null, true);
  });
}

/** 바깥 링크: 앱은 기본 브라우저로(열 수 있는 주소는 capabilities/default.json), 원격은 새 탭 */
export async function openLink(url: string) {
  if (!IN_TAURI) return void window.open(url, "_blank", "noopener");
  const { openUrl } = await import("@tauri-apps/plugin-opener");
  await openUrl(url);
}

export async function reveal(path: string) {
  if (!IN_TAURI) return;
  const { revealItemInDir } = await import("@tauri-apps/plugin-opener");
  await revealItemInDir(path);
}

/** 노이즈 기록(평평한 배열: 채널마다 [밝기 경계 bins+1][σ 대역 nb × 구간 bins]) */
export type Profiles = { auto: number[]; box: number[] | null; nb: number; bins: number };
export type Box = { x: number; y: number; w: number; h: number };
export type Noise = { mode: "auto" } | { mode: "manual"; data: number[]; boxes: Box[]; from: "boxes" | "file"; name?: string };

/** 채널 c·대역 b 의 밝기 구간별 σ */
export function sigmaRow(flat: number[], nb: number, bins: number, c: number, b: number): number[] {
  const per = bins + 1 + nb * bins,
    o = c * per + bins + 1 + b * bins;
  return flat.slice(o, o + bins);
}

export async function saveFile(name: string): Promise<string | null> {
  if (REMOTE) return remotePick({ mode: "save", name, exts: ["json"], title: t("노이즈 기록 저장", "Save noise profile") });
  if (!IN_TAURI) return null;
  const { save } = await import("@tauri-apps/plugin-dialog");
  return save({ defaultPath: name, filters: [{ name: t("노이즈 기록", "Noise profile"), extensions: ["json"] }] });
}

export async function openFile(): Promise<string | null> {
  if (REMOTE) return remotePick({ mode: "file", exts: ["json"], title: t("노이즈 기록 열기", "Open noise profile") });
  if (!IN_TAURI) return null;
  const { open } = await import("@tauri-apps/plugin-dialog");
  const r = await open({ multiple: false, filters: [{ name: t("노이즈 기록", "Noise profile"), extensions: ["json"] }] });
  return typeof r === "string" ? r : null;
}
