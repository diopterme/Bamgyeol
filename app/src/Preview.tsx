// 미리보기: 보이는 영역만 엔진에 달라고 함(뒤쪽 vn_preview). 끌기 = 옮기기, 휠 = 확대, 반반 선 끌기.
// 층: orig(원본) · A(지금 설정). 화면 = 반반 / 나란히 / 한 장 / 지운 것(원본 − 결과 4배).
// hdr = WebGPU 캔버스(P3 확장)로 HDR 밝기 그대로, 아니면 2D 캔버스(일반 밝기로 바꾼 것). 겹쳐 보기는 위에 2D 캔버스 따로.
// 원격(http 주소라 WebGPU 없음) HDR = 서버가 만든 HDR AVIF 를 <img> 로 그대로(캔버스에 옮기면 일반 밝기로 줄어듦).
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { REMOTE, type Settings } from "./api";
import { HdrPainter, gpuDevice, type Item } from "./hdr";
import { diffBitmap, useLayer, wantRect, type Got, type Rect, type View } from "./previewTiles";
import { usePanZoom, type Tools } from "./usePanZoom";
import { t } from "./i18n";

export type Layer = "orig" | "A";
export type Panes = { kind: "split" | "side" | "single" | "diff"; left: Layer; right?: Layer; labels: [string, string?] };
export const ZOOM_HOW = matchMedia("(pointer: coarse)").matches ? t("두 손가락을 벌리면", "spread two fingers") : t("휠을 돌리면", "scroll the wheel"); // 확대하는 법(안내 글)

type Layers = Record<Layer, { tiles: Got[] }>;
type Place = (g: { r: Rect }) => { x: number; y: number; w: number; h: number };
type DrawIn = {
  panes: Panes;
  L: Layers;
  PW: number;
  PH: number;
  split: number;
  diff: { bmp: ImageBitmap; r: Rect } | null;
  place: Place;
  pixelated: boolean;
};

/** HDR 칸 i: 조각 텍스처를 WebGPU 로(반반이면 왼쪽 층을 선까지만) */
function drawHdr(p: HdrPainter, i: number, d: DrawIn) {
  const { panes, L, PW, PH, split, place, pixelated } = d;
  const layer = i === 0 ? panes.left : panes.right;
  const items: Item[] = [];
  const add = (gs: Got[], clipW?: number) =>
    gs.forEach(g => {
      if (g.tex) items.push({ tex: g.tex, ...place(g), clipW });
    });
  if (panes.kind === "split" && i === 0) {
    add(L[panes.right!].tiles);
    add(L[panes.left].tiles, (PW * split) / 100);
  } else if (layer) add(L[layer].tiles);
  p.draw(PW, PH, window.devicePixelRatio || 1, items, pixelated);
}

/** 일반 밝기 칸 i: 조각 비트맵을 2D 캔버스로 */
function drawSdr(c: HTMLCanvasElement, i: number, d: DrawIn) {
  const { panes, L, PW, PH, split, diff, place, pixelated } = d;
  const layer = i === 0 ? panes.left : panes.right;
  const dpr = window.devicePixelRatio || 1;
  c.width = Math.round(PW * dpr);
  c.height = Math.round(PH * dpr);
  const ctx = c.getContext("2d")!;
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.imageSmoothingEnabled = !pixelated;
  const drawGot = (g: { bmp?: ImageBitmap; r: Rect }) => {
    if (!g.bmp) return;
    const q = place(g);
    ctx.drawImage(g.bmp, q.x, q.y, q.w, q.h);
  };
  const drawAll = (gs: Got[]) => gs.forEach(drawGot);
  if (panes.kind === "split" && i === 0) {
    drawAll(L[panes.right!].tiles);
    ctx.save();
    ctx.beginPath();
    ctx.rect(0, 0, (PW * split) / 100, PH);
    ctx.clip();
    ctx.clearRect(0, 0, PW, PH);
    drawAll(L[panes.left].tiles);
    ctx.restore();
  } else if (panes.kind === "diff" && i === 0) {
    if (diff) drawGot(diff);
  } else if (layer) drawAll(L[layer].tiles);
}

/** 원격 HDR: AVIF 조각을 <img> 로(clipW = 왼쪽부터 이만큼만) */
function HdrImgs({ gs, clipW, PW, place, pixelated }: { gs: Got[]; clipW?: number; PW: number; place: Place; pixelated: boolean }) {
  return (
    <div className="hdrimg" style={clipW === undefined ? undefined : { clipPath: `inset(0 ${Math.max(0, PW - clipW)}px 0 0)` }}>
      {gs
        .filter(g => g.url)
        .map(g => {
          const q = place(g);
          return (
            <img
              key={g.seq}
              src={g.url}
              alt=""
              draggable={false}
              style={{ left: q.x, top: q.y, width: (q.w * g.nw!) / g.pw, height: (q.h * g.nh!) / g.ph, imageRendering: pixelated ? "pixelated" : "auto" }}
            />
          );
        })}
    </div>
  );
}

const lbl = (txt?: string, cls = "l") => (txt ? <span className={"lb " + cls}>{txt}</span> : null);

type Props = Tools & {
  iw: number;
  ih: number;
  t: number;
  panes: Panes;
  A: Settings | null;
  view: View;
  setView: (v: View) => void;
  split: number;
  setSplit: (p: number) => void;
  overlay?: (ctx: CanvasRenderingContext2D, map: (x: number, y: number) => [number, number], s: number) => void;
  hint?: string;
  hdr?: boolean;
  note?: string;
  full?: boolean; // 큰 원본도 원래 크기로 계산(아니면 4K 이하로 줄여 빠르게)
  rev?: number; // 바뀌면 결과를 다시 받음(밝기 먼저 훑기 끝 = 깜빡임 곱이 바뀜)
};

/** 칸 크기 재기 + 보이는 곳·화면 맞춤 전체 계산 */
function useGeometry(box: React.RefObject<HTMLDivElement | null>, iw: number, ih: number, side: boolean, view: View) {
  const [size, setSize] = useState({ W: 0, H: 0 });
  useLayoutEffect(() => {
    const ro = new ResizeObserver(() => {
      const r = box.current!.getBoundingClientRect();
      setSize({ W: r.width, H: r.height });
    });
    ro.observe(box.current!);
    return () => ro.disconnect();
  }, [box]);
  const PW = side ? (size.W - 3) / 2 : size.W,
    PH = size.H;
  const fit = PW > 0 ? Math.min(PW / iw, PH / ih) : 0;
  const s = fit * view.z;
  const rect = PW > 0 && iw > 0 ? wantRect(iw, ih, PW, PH, s, view) : null;
  const base = PW > 0 && iw > 0 ? wantRect(iw, ih, PW, PH, fit, { z: 1, cx: iw / 2, cy: ih / 2 }) : null;
  return { PW, PH, fit, s, rect, base };
}

type Ref<T> = React.RefObject<T | null>;
type Geometry = ReturnType<typeof useGeometry>;

/** 두 층(원본·지금 설정): 보는 법에 필요한 것만 받음. WebGPU 있는지 알기 전엔 안 받음(방식이 바뀌면 다시 받아야 함) */
function useLayers(props: Props, geo: Geometry, hdr: boolean, waitDev: boolean, viaImg: boolean) {
  const { panes, t, iw, ih } = props;
  const { rect, base } = geo;
  const need = new Set<Layer>([panes.left, ...(panes.right ? [panes.right] : [])]);
  if (panes.kind === "diff") {
    need.add("orig");
    need.add("A");
  }
  return {
    orig: useLayer(need.has("orig") && !waitDev, t, rect, base, iw, ih, null, hdr, !!props.full, 0, viaImg),
    A: useLayer(need.has("A") && !!props.A && !waitDev, t, rect, base, iw, ih, props.A, hdr, !!props.full, props.rev, viaImg),
  };
}
type LayerSet = ReturnType<typeof useLayers>;

/** 지운 것만 보기 그림(두 층 또렷한 조각이 다 오면) */
function useDiffImage(kind: Panes["kind"], L: LayerSet) {
  const [diff, setDiff] = useState<{ bmp: ImageBitmap; r: Rect } | null>(null);
  useEffect(() => {
    if (kind !== "diff" || !L.orig.got || !L.A.got) return setDiff(null);
    diffBitmap(L.orig.got, L.A.got)
      ?.then(setDiff)
      .catch(() => setDiff(null));
  }, [kind, L.orig.got, L.A.got]);
  return diff;
}

type Paint = {
  cvs: Ref<HTMLCanvasElement>[];
  ovc: Ref<HTMLCanvasElement>;
  painters: { current: Map<HTMLCanvasElement, HdrPainter> };
  dev: GPUDevice | null | undefined;
  hdr: boolean;
  d: DrawIn;
  overlay: Props["overlay"];
  map: (x: number, y: number) => [number, number];
  s: number;
};

/** 그리기: 렌더마다 칸(HDR = WebGPU, 아니면 2D) + 겹쳐 보기 */
function usePaintPanes({ cvs, ovc: ovcRef, painters: paintersRef, dev, hdr, d, overlay, map, s }: Paint) {
  const { PW, PH } = d;
  useEffect(() => {
    cvs.forEach((ref, i) => {
      const c = ref.current;
      if (!c || PW <= 0) return;
      if (!hdr) return drawSdr(c, i, d);
      if (!dev) return; // 원격 <img> 는 PaneSet
      let p = paintersRef.current.get(c);
      if (!p) {
        p = new HdrPainter(c, dev);
        paintersRef.current.set(c, p);
      }
      drawHdr(p, i, d);
    });
    const o = ovcRef.current;
    if (o && PW > 0) {
      const dpr = window.devicePixelRatio || 1;
      o.width = Math.round(PW * dpr);
      o.height = Math.round(PH * dpr);
      const ctx = o.getContext("2d")!;
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      overlay?.(ctx, map, s);
    }
  });
}

type PaneProps = { side: boolean; viaImg: boolean; ck: string; cvs: Ref<HTMLCanvasElement>[]; ovc: Ref<HTMLCanvasElement>; d: DrawIn };

/** 칸: 나란히면 둘, 아니면 하나 + 겹쳐 보기 캔버스 + 반반 선. 원격 HDR 은 캔버스 대신 <img> */
function PaneSet({ side, viaImg, ck, cvs, ovc, d }: PaneProps) {
  const { panes, L, PW, split, place, pixelated } = d;
  const imgs = (gs: Got[], clipW?: number) => <HdrImgs gs={gs} clipW={clipW} PW={PW} place={place} pixelated={pixelated} />;
  const pane = (i: number) => {
    if (!viaImg) return <canvas key={ck + i} ref={cvs[i]} />;
    const layer = i === 0 ? panes.left : panes.right;
    if (panes.kind === "split" && i === 0)
      return (
        <>
          {imgs(L[panes.right!].tiles)}
          {imgs(L[panes.left].tiles, (PW * split) / 100)}
        </>
      );
    return layer ? imgs(L[layer].tiles) : null;
  };
  if (side)
    return (
      <div className="sbs">
        <div>
          {pane(0)}
          {lbl(panes.labels[0])}
        </div>
        <div>
          {pane(1)}
          {lbl(panes.labels[1])}
        </div>
      </div>
    );
  return (
    <>
      {pane(0)}
      <canvas ref={ovc} className="ov" style={{ pointerEvents: "none" }} />
      {lbl(panes.labels[0])}
      {panes.kind === "split" && lbl(panes.labels[1], "r")}
      {panes.kind === "split" && <div className="dv" style={{ left: split + "%" }} />}
    </>
  );
}

/** 붓 둘레 · 그리는 중인 네모 */
function Marks({ paint, pz }: { paint: Tools["paint"]; pz: ReturnType<typeof usePanZoom> }) {
  return (
    <>
      {paint && pz.hover && (
        <div className="brush" style={{ left: pz.hover.x - paint.r, top: pz.hover.y - paint.r, width: 2 * paint.r, height: 2 * paint.r }} />
      )}
      {pz.band && (
        <div
          className="mbox"
          style={{
            left: Math.min(pz.band.x0, pz.band.x1),
            top: Math.min(pz.band.y0, pz.band.y1),
            width: Math.abs(pz.band.x1 - pz.band.x0),
            height: Math.abs(pz.band.y1 - pz.band.y0),
          }}
        />
      )}
    </>
  );
}

/** 계산 중 · 안내 · 알림 · 오류 */
function Status({ L, hint, note }: { L: LayerSet; hint?: string; note?: string }) {
  const busy = L.orig.busy || L.A.busy;
  const rough = [L.orig, L.A].some(l => l.rough);
  const err = L.A.err || L.orig.err;
  return (
    <>
      {busy &&
        (L.A.busy && !L.A.tiles.length ? (
          <span className="busy big">{t("결과 그리는 중…", "Drawing the result…")}</span>
        ) : (
          <span className="busy">
            {rough ? t("대략 그림이에요. 원래 크기로 계산 중…", "Rough preview. Calculating at full size…") : t("계산 중…", "Calculating…")}
          </span>
        ))}
      {hint && <span className="hint">{hint}</span>}
      {note && <span className="lb c">{note}</span>}
      {err && <div className="errline err">{err}</div>}
    </>
  );
}

export function Preview(props: Props) {
  const { iw, ih, panes, view, setView, split, setSplit, paint } = props;
  const hdr = !!props.hdr && panes.kind !== "diff"; // 지운 것만 보기는 일반 밝기로
  const box = useRef<HTMLDivElement>(null);
  const cvs = [useRef<HTMLCanvasElement>(null), useRef<HTMLCanvasElement>(null)];
  const ovc = useRef<HTMLCanvasElement>(null);
  const painters = useRef(new Map<HTMLCanvasElement, HdrPainter>());
  const [dev, setDev] = useState<GPUDevice | null | undefined>(undefined); // undefined = 아직 모름
  useEffect(() => {
    if (hdr) gpuDevice().then(setDev);
  }, [hdr]);

  const side = panes.kind === "side";
  const geo = useGeometry(box, iw, ih, side, view);
  const { PW, PH, fit, s } = geo;
  const viaImg = hdr && REMOTE && dev === null;
  const L = useLayers(props, geo, hdr, hdr && dev === undefined, viaImg);
  const diff = useDiffImage(panes.kind, L);

  const map = (x: number, y: number): [number, number] => [(x - view.cx) * s + PW / 2, (y - view.cy) * s + PH / 2];
  const place: Place = g => {
    const [dx, dy] = map(g.r.x, g.r.y);
    return { x: dx, y: dy, w: g.r.w * s, h: g.r.h * s };
  };
  const d: DrawIn = { panes, L, PW, PH, split, diff, place, pixelated: s * (window.devicePixelRatio || 1) >= 2 };
  usePaintPanes({ cvs, ovc, painters, dev, hdr, d, overlay: props.overlay, map, s });

  const pz = usePanZoom(box, { PW, PH, iw, ih, fit, s, side }, view, setView, setSplit, props);
  const ck = hdr ? "hdr" : "sdr"; // 캔버스는 한 번 정한 그리기 방식을 못 바꿈 → 방식이 바뀌면 새 캔버스
  return (
    <div
      ref={box}
      className={"pvbox" + (props.onBox || paint ? " draw" : pz.panning ? " panning" : " split")}
      onPointerDown={pz.onDown}
      onPointerMove={pz.onMove}
      onPointerUp={pz.onLift}
      onPointerCancel={pz.onLift}
      onPointerLeave={() => pz.setHover(null)}
      onDoubleClick={() => setView({ z: 1, cx: iw / 2, cy: ih / 2 })}
    >
      <PaneSet side={side} viaImg={viaImg} ck={ck} cvs={cvs} ovc={ovc} d={d} />
      <Marks paint={paint} pz={pz} />
      <Status L={L} hint={props.hint} note={props.note} />
    </div>
  );
}
