// 미리보기 조각: 보이는 곳만 엔진에 달라고 하고, 받은 조각을 기억해 옮기거나 되돌아올 때 다시 안 받음
import { useEffect, useRef, useState } from "react";
import { region, type Settings } from "./api";
import { makeTexture } from "./hdr";

export type View = { z: number; cx: number; cy: number }; // z = 화면 맞춤의 몇 배, (cx, cy) = 가운데(장 좌표)
export type Rect = { x: number; y: number; w: number; h: number; down: number };
// r = 받은 곳(뒤쪽이 맞춘 것), want = 달라고 한 곳(있나 볼 때), url = AVIF(nw·nh = 짝수로 늘린 크기)
export type Got = {
  bmp?: ImageBitmap;
  tex?: GPUTexture;
  url?: string;
  nw?: number;
  nh?: number;
  pix: Uint8ClampedArray;
  pw: number;
  ph: number;
  r: Rect;
  want: Rect;
  bkey: string;
  hdr: boolean;
  rough?: boolean;
  whole?: boolean;
  seq: number;
};

const MAX_PIXELS = 4_500_000; // 한 번에 받는 그림 크기 상한(넘으면 더 줄여 받음)
const GROW = 0.2; // 보이는 곳 둘레로 폭·높이의 이만큼 더 받아 둠 → 조금 옮기면 다시 안 받음
const GROW_PIXELS = 2 * MAX_PIXELS; // 넓혀 받는 그림 크기 상한(넘으면 둘레를 줄임, 줄임 배수는 그대로)
const CACHE_PIXELS = 24_000_000; // 층마다 기억하는 조각 화소 합(9K HDR 약 190MB) — 넘으면 오래된 것부터 버림

export function wantRect(iw: number, ih: number, W: number, H: number, s: number, v: View): Rect {
  const dpr = window.devicePixelRatio || 1;
  const x0 = Math.max(0, v.cx - W / 2 / s),
    x1 = Math.min(iw, v.cx + W / 2 / s);
  const y0 = Math.max(0, v.cy - H / 2 / s),
    y1 = Math.min(ih, v.cy + H / 2 / s);
  let down = Math.max(1, Math.floor(1 / (s * dpr)));
  while (((x1 - x0) / down) * ((y1 - y0) / down) > MAX_PIXELS) down++;
  const x = Math.floor(x0 / down) * down,
    y = Math.floor(y0 / down) * down;
  const w = Math.min(Math.ceil((x1 - x) / down) * down, Math.floor((iw - x) / down) * down);
  const h = Math.min(Math.ceil((y1 - y) / down) * down, Math.floor((ih - y) / down) * down);
  return { x, y, w: Math.max(down, w), h: Math.max(down, h), down };
}

/** 보이는 곳 r 을 둘레로 넓힘(같은 줄임, 장 안) */
function grow(r: Rect, iw: number, ih: number): Rect {
  const d = r.down,
    m = Math.max(0, Math.min(GROW, (Math.sqrt(GROW_PIXELS / ((r.w / d) * (r.h / d))) - 1) / 2));
  const x = Math.max(0, Math.floor((r.x - r.w * m) / d) * d),
    y = Math.max(0, Math.floor((r.y - r.h * m) / d) * d);
  const x1 = Math.max(r.x + r.w, Math.min(Math.floor(iw / d) * d, Math.ceil((r.x + r.w * (1 + m)) / d) * d));
  const y1 = Math.max(r.y + r.h, Math.min(Math.floor(ih / d) * d, Math.ceil((r.y + r.h * (1 + m)) / d) * d));
  return { x, y, w: x1 - x, h: y1 - y, down: d };
}

const contains = (a: Rect, b: Rect) => a.down === b.down && a.x <= b.x && a.y <= b.y && a.x + a.w >= b.x + b.w && a.y + a.h >= b.y + b.h;

const free = (g: Got) => {
  g.tex?.destroy();
  if (g.url) URL.revokeObjectURL(g.url);
};

/** 새 조각을 더함: 다른 장·설정의 조각은 새 것이 오면 버림(그전까지는 자리 채움) — 단 화면 맞춤 전체는 새 전체가 올 때까지
 *  하나 남겨 바닥으로(장·설정을 바꾸고 옮기면 검정 대신 앞 그림). 화소 합이 넘으면 오래된 것부터(화면 맞춤 전체는 남김) */
function keep(old: Got[], g: Got): Got[] {
  const out = [...old.filter(x => x.bkey === g.bkey), g];
  const floor = out.some(x => x.whole) ? undefined : old.filter(x => x.bkey !== g.bkey && x.whole).at(-1);
  const drop = old.filter(x => x.bkey !== g.bkey && x !== floor);
  let sum = out.reduce((a, x) => a + x.pw * x.ph, 0);
  for (let i = 0; sum > CACHE_PIXELS && i < out.length - 1;) {
    if (out[i].whole) {
      i++;
      continue;
    }
    sum -= out[i].pw * out[i].ph;
    drop.push(...out.splice(i, 1));
  }
  drop.forEach(free);
  return floor ? [floor, ...out] : out;
}

/** 받은 그림 → 조각(HDR = GPU 텍스처, 원격 HDR = AVIF 주소, 일반 = 비트맵) */
async function fetchTile(
  w: Rect,
  next: { full: boolean; rough: boolean; whole?: boolean }, // whole = 화면 맞춤 전체를 덮음(바닥, 기억에서 안 버림)
  p: { t: number; settings: Settings | null; hdr: boolean; avif: boolean; bkey: string; seq: number },
): Promise<Got> {
  const { t, settings, hdr, avif, bkey, seq } = p;
  const px = await region({ t, x: w.x, y: w.y, w: w.w, h: w.h, down: w.down, settings, hdr, full: next.full, rough: next.rough, avif });
  // HDR 은 그림이 GPU 에 있고 지운 것만 보기에 안 씀 → 화소를 안 들고 있음(기억하는 조각 메모리 반)
  const g: Got = {
    pix: hdr ? new Uint8ClampedArray(0) : px.data,
    pw: px.w,
    ph: px.h,
    r: { ...px.cover, down: w.down },
    want: w,
    bkey,
    hdr,
    rough: next.rough,
    whole: !!next.whole,
    seq,
  };
  if (px.avif) {
    g.url = URL.createObjectURL(px.avif);
    const im = new Image();
    im.src = g.url;
    await im.decode();
    g.nw = im.naturalWidth;
    g.nh = im.naturalHeight;
  } else if (hdr) g.tex = (await makeTexture(new Uint8Array(px.data.buffer, px.data.byteOffset, px.data.byteLength), px.w, px.h)) ?? undefined;
  else g.bmp = await createImageBitmap(new ImageData(px.data as ImageDataArray, px.w, px.h));
  return g;
}

/** 이 설정으로 받은 조각(mine) 중 보이는 곳을 덮는 또렷한 것·대략 그림이 있나, 다음에 받을 것은 무엇인가 */
function planFetch(mine: Got[], on: boolean, r: Rect | null, base: Rect | null, iw: number, ih: number, full: boolean) {
  const sharp = r ? (mine.filter(g => !g.rough && contains(g.want, r)).at(-1) ?? null) : null;
  const roughHit = !!r && mine.some(g => contains(g.want, r));
  const hasBase = !base || mine.some(g => contains(g.want, base));
  const want = r && grow(r, iw, ih);
  const whole = !!want && !!base && contains(want, base); // 화면 맞춤으로 볼 때 받는 것 = 바닥
  const next =
    !on || !want
      ? null
      : !sharp
        ? full && !roughHit
          ? { want, full: false, rough: true, whole }
          : { want, full, rough: false, whole }
        : !hasBase
          ? { want: base!, full: false, rough: full, whole: true }
          : null;
  return { sharp, roughHit, next };
}

/** 그리는 차례: 지금 설정 것이 위, 거친 것 밑·고운 것 위. 다른 방식(HDR↔일반)으로 받은 그림은 그 방식 캔버스에만 */
const drawOrder = (tiles: Got[], hdr: boolean, bkey: string) =>
  tiles
    .filter(g => g.hdr === hdr)
    .sort((a, b) => +(a.bkey === bkey) - +(b.bkey === bkey) || b.r.w / b.pw - a.r.w / a.pw || +!a.rough - +!b.rough || a.seq - b.seq);

/** 원본을 닫거나 새로 열어 층이 내려가면 GPU 텍스처·AVIF 주소를 바로 돌려줌 */
function useFreeOnUnmount(tiles: Got[]) {
  const live = useRef<Got[]>([]);
  useEffect(() => {
    live.current = tiles;
  }, [tiles]);
  useEffect(() => () => live.current.forEach(free), []);
}

/** 한 층: 받은 조각을 기억해 두고, 보이는 곳이 없을 때만 받음(하나씩 — 끝나면 그때 보이는 곳을 다시 봄).
 * 순서 = 보이는 곳(둘레 넓혀, full 이면 빠른 크기 대략 그림 먼저) → 화면 맞춤 전체(옮길 때 검정 대신 바닥). 그릴 때는 거친 것 밑, 고운 것 위 */
export function useLayer(
  on: boolean,
  t: number,
  r: Rect | null,
  base: Rect | null,
  iw: number,
  ih: number,
  settings: Settings | null,
  hdr: boolean,
  full: boolean,
  rev = 0,
  avif = false,
) {
  const [tiles, setTiles] = useState<Got[]>([]);
  const [running, setRunning] = useState(false);
  const [err, setErr] = useState("");
  const [failed, setFailed] = useState("");
  const seq = useRef(0);
  const bkey = JSON.stringify([t, settings, hdr, full, rev, avif]);
  const { sharp, roughHit, next } = planFetch(
    tiles.filter(g => g.bkey === bkey),
    on,
    r,
    base,
    iw,
    ih,
    full,
  );
  const nkey = next ? JSON.stringify([bkey, next]) : "";
  useEffect(() => {
    if (!next || running || failed === nkey) return;
    setRunning(true);
    fetchTile(next.want, next, { t, settings, hdr, avif, bkey, seq: ++seq.current })
      .then(g => {
        setTiles(old => keep(old, g));
        setErr("");
      })
      .catch(e => {
        setFailed(nkey);
        setErr(String(e));
      })
      .finally(() => setRunning(false));
    // eslint-disable-next-line react-hooks/exhaustive-deps -- 받을 곳·장·설정은 전부 nkey 글자에 들어 있음(객체는 렌더마다 새로 생김)
  }, [nkey, running, failed]);
  useFreeOnUnmount(tiles);
  const order = on ? drawOrder(tiles, hdr, bkey) : [];
  const waiting = on && !!r && !sharp && failed !== nkey;
  return { tiles: order, got: sharp && sharp.hdr === hdr ? sharp : null, busy: waiting, rough: waiting && roughHit, err: on ? err : "" };
}

/** 지운 것만 보기: 원본 − 결과 4배(두 조각이 겹치는 곳) */
export function diffBitmap(a: Got, b: Got): Promise<{ bmp: ImageBitmap; r: Rect }> | null {
  if (a.hdr || b.hdr) return null;
  const sa = a.r.w / a.pw,
    sb = b.r.w / b.pw; // 그림 한 칸 = 장 화소 몇 개
  if (sa !== sb) return null;
  const x0 = Math.max(a.r.x, b.r.x),
    y0 = Math.max(a.r.y, b.r.y);
  const w = Math.floor((Math.min(a.r.x + a.r.w, b.r.x + b.r.w) - x0) / sa),
    h = Math.floor((Math.min(a.r.y + a.r.h, b.r.y + b.r.h) - y0) / sa);
  if (w <= 0 || h <= 0) return null;
  const ax = Math.round((x0 - a.r.x) / sa),
    ay = Math.round((y0 - a.r.y) / sa),
    bx = Math.round((x0 - b.r.x) / sa),
    by = Math.round((y0 - b.r.y) / sa);
  const out = new Uint8ClampedArray(w * h * 4);
  for (let y = 0; y < h; y++)
    for (let x = 0; x < w; x++) {
      const i = (y * w + x) * 4,
        ia = ((ay + y) * a.pw + ax + x) * 4,
        ib = ((by + y) * b.pw + bx + x) * 4;
      for (let c = 0; c < 3; c++) out[i + c] = 128 + 4 * (a.pix[ia + c] - b.pix[ib + c]);
      out[i + 3] = 255;
    }
  return createImageBitmap(new ImageData(out, w, h)).then(bmp => ({ bmp, r: { x: x0, y: y0, w: w * sa, h: h * sa, down: a.r.down } }));
}
