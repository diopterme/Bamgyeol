// 브라우저에서 화면만 볼 때(Tauri 밖, npm run dev): 뒤쪽 흉내. 그림은 별·땅 무늬 + 노이즈, 결과는 노이즈를 줄인 것.
import schema from "./schema.json";

const W = 4096,
  H = 2304,
  N = 549;
const subs: Record<string, ((p: unknown) => void)[]> = {};
const emit = (ev: string, p: unknown) => (subs[ev] ?? []).forEach(f => f(p));
export async function listen(ev: string, f: (p: unknown) => void) {
  (subs[ev] ??= []).push(f);
  return () => {
    subs[ev] = subs[ev].filter(g => g !== f);
  };
}

function rnd(seed: number) {
  let s = seed % 2147483647 || 1;
  return () => (s = (s * 16807) % 2147483647) / 2147483647;
}
const means = Array.from({ length: N }, (_, i) => {
  const r = rnd(i + 3);
  return 0.4 + 0.1 * Math.sin(i / 90) + (r() - 0.5) * 0.04;
});
const g = means.map((m, i) => {
  let s = 0,
    c = 0;
  for (let j = i - 7; j <= i + 7; j++)
    if (j >= 0 && j < N) {
      s += means[j];
      c++;
    }
  return s / c / m;
});
let jobs: Record<string, unknown>[] = [];
let gen = 0;
let full = false; // 밝기 먼저 훑기 끝났나
let fullRun = 0; // 훑기 차례(그만두면 늘어남)
let undo: boolean[] = [],
  redo: boolean[] = []; // 하늘 칠 되돌리기(흉내는 수만 셈)
let strip = false; // 훑기 전 장면 줄 그림(30장) 만들었나
const flicker = (gx = 10) =>
  full
    ? { means, g, gy: 6, gx, moves: new URLSearchParams(location.search).has("moves"), has_sky: true, sky_edited: false, thumb_ks: [], fast: 1, full }
    : { means: [], g: [], gy: 6, gx, moves: new URLSearchParams(location.search).has("moves"), has_sky: true, sky_edited: false, thumb_ks: [], fast: 1, full };

function pixel(x: number, y: number, t: number, noise: number): [number, number, number] {
  const ground = y > H * 0.68 + Math.sin(x / 300) * 60;
  let r = ground ? 30 : 18 + (y / H) * 40,
    gg = ground ? 26 : 22 + (y / H) * 30,
    b = ground ? 22 : 48 + (y / H) * 60;
  const h = ((Math.floor(x / 8) * 73856093) ^ (Math.floor(y / 8) * 19349663)) >>> 0;
  if (!ground && h % 97 === 0) {
    r = gg = b = 230;
  }
  const n = Math.sin(x * 12.9898 + y * 78.233 + t * 3.1) * 43758.5453;
  const v = (n - Math.floor(n) - 0.5) * noise;
  return [r + v * 1.2, gg + v, b + v * 1.4];
}

type Args = Record<string, any>;

function openSource(a: Args) {
  const my = ++gen;
  const photo = !String(a.path).endsWith(".mov");
  full = strip = false;
  // 진짜 순서대로(?slow 면 큰 사진 묶음처럼 천천히): 그림 → 근처 24장 → 하늘 → 깜빡임 → 끝
  const sp = new URLSearchParams(location.search).has("slow") ? 10 : 1;
  const at = (ms: number, ev: Record<string, unknown>) => setTimeout(() => my === gen && emit("scan", { gen: my, ...ev }), ms * sp);
  at(80, { step: "pic" });
  for (let d = 0; d <= 24; d++) at(100 + d * 20, { step: "luma", done: d, total: 24 });
  at(600, { step: "sky", done: 0, total: 0 });
  at(700, { step: "flicker", done: 0, total: 0 });
  at(800, { step: "ready", flicker: flicker() });
  setTimeout(() => {
    if (my === gen) {
      strip = true;
      emit("strip", { gen: my });
    }
  }, 1500 * sp);
  return {
    gen: my,
    path: a.path,
    name: String(a.path).split("/").pop(),
    kind: photo ? "photo" : "video",
    width: W,
    height: H,
    frames: N,
    fps: 30,
    bits: photo ? 16 : 10,
    primaries: "bt2020",
    transfer: "pq",
    matrix: "bt2020",
    format: photo ? "jxl" : "prores",
    untagged: [],
  };
}

function scanStop() {
  fullRun++;
  return null;
}

function scanAll() {
  const my = gen,
    run = ++fullRun;
  let k = 0;
  const tick = () => {
    if (my !== gen || run !== fullRun) return;
    k += 20;
    if (k < N) {
      emit("fullscan", { gen: my, step: "luma", done: k, total: N });
      setTimeout(tick, 60);
      return;
    }
    full = true;
    emit("fullscan", { gen: my, step: "done", flicker: flicker() });
  };
  setTimeout(tick, 100);
  return null;
}

async function previewRegion(a: Args) {
  await new Promise(r => setTimeout(r, a.settings ? 120 : 20));
  const w = (a.w / a.down) | 0,
    h = (a.h / a.down) | 0;
  const buf = new ArrayBuffer(24 + w * h * 4),
    dv = new DataView(buf);
  [h, w, a.x, a.y, a.w, a.h].forEach((v, i) => dv.setUint32(i * 4, v, true));
  const px = new Uint8ClampedArray(buf, 24);
  const noise = a.settings ? 40 / (Number(a.settings.window ?? 5) + 1) : 70;
  for (let y = 0; y < h; y++)
    for (let x = 0; x < w; x++) {
      const [r, gg, b] = pixel(a.x + x * a.down, a.y + y * a.down, a.t, noise);
      px.set([r, gg, b, 255], (y * w + x) * 4);
    }
  return buf;
}

function thumbs() {
  const n = full ? 120 : strip ? 30 : 0,
    th = n ? 54 : 0,
    tw = n ? 96 : 0;
  const buf = new ArrayBuffer(12 + n * th * tw * 3 + n * 4),
    dv = new DataView(buf);
  [n, th, tw].forEach((v, i) => dv.setUint32(i * 4, v, true));
  const rgb = new Uint8Array(buf, 12, n * th * tw * 3);
  for (let i = 0; i < n; i++)
    for (let y = 0; y < th; y++)
      for (let x = 0; x < tw; x++) {
        const [r, gg, b] = pixel(x * (W / tw), y * (H / th), i, 20);
        rgb.set([r * (0.8 + 0.4 * means[((i * N) / n) | 0]), gg, b], ((i * th + y) * tw + x) * 3);
      }
  for (let i = 0; i < n; i++) dv.setUint32(12 + n * th * tw * 3 + i * 4, Math.floor((i * N) / n), true);
  return buf;
}

function openPic() {
  const w = 640,
    h = ((w * H) / W) | 0,
    buf = new ArrayBuffer(8 + w * h * 3),
    dv = new DataView(buf);
  dv.setUint32(0, h, true);
  dv.setUint32(4, w, true);
  const px = new Uint8Array(buf, 8);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) px.set(pixel((x * W) / w, (y * H) / h, N >> 1, 0).slice(0, 3), (y * w + x) * 3);
  return buf;
}

function skyOverlay() {
  const w = 640,
    h = 360,
    buf = new ArrayBuffer(8 + w * h),
    dv = new DataView(buf);
  dv.setUint32(0, h, true);
  dv.setUint32(4, w, true);
  const v = new Uint8Array(buf, 8);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) v[y * w + x] = y < h * 0.68 + Math.sin((x * 6.4) / 300) * 10 ? 255 : 0;
  return buf;
}

function skyPaint(a: Args, cmd: string) {
  undo = [...undo.slice(-19), cmd === "sky_paint" || a.t !== null];
  redo = [];
  return { edited: cmd === "sky_paint" || a.t !== null, undo: undo.length, redo: 0 };
}

function skyMotion(a: Args) {
  return { edited: undo.length > 0, undo: undo.length, redo: redo.length, motion_t: a.t, measured: true };
}

function skyUndo(a: Args) {
  const [from, to] = a.redo ? [redo, undo] : [undo, redo];
  if (from.length) {
    to.push(true);
    from.pop();
  }
  return { edited: undo.length > 0, undo: undo.length, redo: redo.length };
}

function jobAdd(a: Args) {
  const j = {
    ...a.job,
    id: jobs.length + 1,
    state: jobs.some(x => x.state === "run") ? "wait" : "run",
    progress: { done: 40, total: 549, chunks: 12, chunks_left: 11, sec_per_frame: 0.62, eta_sec: 315 },
  };
  jobs = [...jobs, j];
  emit("jobs", jobs);
  return j.id;
}

function jobAct(a: Args) {
  jobs = jobs
    .map(j => (j.id !== a.id ? j : { ...j, state: a.act === "stop" ? "paused" : a.act === "resume" ? "wait" : j.state }))
    .filter(j => !(a.act === "remove" && j.id === a.id));
  emit("jobs", jobs);
  return null;
}

function jobMove(a: Args) {
  const m = jobs.find(j => j.id === a.id)!,
    rest = jobs.filter(j => j.id !== a.id);
  jobs = [...rest.slice(0, a.to), m, ...rest.slice(a.to)];
  emit("jobs", jobs);
  return null;
}

function noiseProfiles(a: Args) {
  // 채널 3 × [밝기 경계 9][σ 대역 3 × 구간 8], 네모가 있으면 조금 큰 값
  const prof = (k: number) =>
    Array.from({ length: 3 }, () => [
      ...Array.from({ length: 9 }, (_, i) => i / 8),
      ...Array.from({ length: 24 }, (_, i) => k * (0.004 + 0.01 * Math.sqrt((i % 8) / 8))),
    ]).flat();
  return { auto: prof(1), box: a.boxes?.length ? prof(1.25) : null, nb: 3, bins: 8 };
}

function noiseSpots(a: Args) {
  // 칸마다 무늬로 20% 고름(별 칸 뺌) — 진짜는 밝기 구간마다 가장 고른 20%라 땅도 들어감
  const w = Math.ceil(W / 8),
    h = Math.ceil(H / 8),
    buf = new ArrayBuffer(8 + w * h),
    dv = new DataView(buf);
  dv.setUint32(0, h, true);
  dv.setUint32(4, w, true);
  const v = new Uint8Array(buf, 8);
  for (let y = 0; y < h; y++)
    for (let x = 0; x < w; x++) {
      const k = ((x * 73856093) ^ (y * 19349663) ^ (a.t * 83492791)) >>> 0;
      v[y * w + x] = k % 5 === 0 && pixel(x * 8 + 4, y * 8 + 4, 0, 0)[0] < 200 ? 1 : 0;
    }
  return buf;
}

function noiseRead() {
  throw new Error("흉내에는 노이즈 기록 파일이 없어요");
}

function readJpg() {
  throw new Error("흉내에는 그림이 없어요");
}

// 명령 이름 → 흉내(뒤쪽 명령과 같은 이름)
const CMDS: Record<string, (a: Args, cmd: string) => unknown> = {
  schema: () => schema,
  system_info: () => ({ memory_gb: 16, gpu: true, cpus: 8, renderer: "/예시/vn-render", renderer_ok: true, os: "macos" }),
  job_list: () => jobs,
  check_settings: () => null,
  open_source: openSource,
  flicker_for: (a: Args) => flicker(((Number(a.settings?.flicker_cells ?? 30) * 6) / 10) | 0),
  scan_stop: scanStop,
  scan_all: scanAll,
  preview_region: previewRegion,
  thumbs: thumbs,
  cells_at: (a: Args) => ({ gy: 6, gx: 10, v: Array.from({ length: 60 }, (_, i) => 1 + Math.sin(i * 1.7 + a.t) * 0.02) }),
  open_pic: openPic,
  close_source: () => ++gen,
  sky_overlay: skyOverlay,
  sky_paint: skyPaint,
  sky_find: skyPaint,
  sky_motion: skyMotion,
  sky_undo: skyUndo,
  job_add: jobAdd,
  job_act: jobAct,
  job_move: jobMove,
  noise_profiles: noiseProfiles,
  noise_spots: noiseSpots,
  noise_fix: () => null,
  noise_write: () => null,
  noise_read: noiseRead,
  read_jpg: readJpg,
};

export async function invoke(cmd: string, a: Args = {}): Promise<unknown> {
  if (!Object.hasOwn(CMDS, cmd)) throw new Error("흉내에 없는 명령: " + cmd);
  return CMDS[cmd](a, cmd);
}
