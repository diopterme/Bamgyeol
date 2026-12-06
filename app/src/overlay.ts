// 미리보기 위 겹쳐 보기(한 번에 하나): 하늘 지도 · 깜빡임 칸 · 노이즈 재는 곳
import { useEffect, useRef, useState } from "react";
import { invoke, noiseSpots, skyOverlay, type Settings } from "./api";
import { t as tr } from "./i18n";

export type Ov = "none" | "sky" | "cells" | "noise";
export const OVS: [Ov, string][] = [
  ["none", tr("없음", "None")],
  ["sky", tr("하늘 지도", "Sky mask")],
  ["cells", tr("깜빡임 칸", "Flicker cells")],
  ["noise", tr("노이즈 재는 곳", "Noise sample areas")],
];
export const SPOT_RGB = [52, 193, 138] as const;
export const SKY_RGB = [255, 178, 102] as const;
export const SKY_ALPHA = 0.45;
export const FLK_UP_RGB = [232, 145, 58] as const; // 깜빡임 칸: 밝게 고침
export const FLK_DOWN_RGB = [76, 141, 255] as const; // 어둡게 고침
const EDGE_COLOR = "#ffd23f";
type Draw = (ctx: CanvasRenderingContext2D, map: (x: number, y: number) => [number, number], s: number) => void;

type Sky = { img: ImageBitmap; edge: Path2D; w: number; h: number };
type Cells = { gy: number; gx: number; v: number[] };
type Spots = { img: ImageBitmap; w: number; h: number };
type Cb<T> = { current: T };

/** 하늘 지도 그림(+ 경계선). 새 그림이 올 때까지 앞 그림을 둠 */
function useSkyImage(on: boolean, flk: unknown, rev: number, loaded: Cb<(() => void) | undefined>, report: Cb<(m: string) => void>) {
  const [sky, setSky] = useState<Sky | null>(null);
  useEffect(() => {
    if (!on) return setSky(null);
    skyOverlay(640)
      .then(o => {
        const img = new ImageData(o.w, o.h);
        for (let i = 0; i < o.v.length; i++) {
          // 하늘 = 연주황, 땅 = 투명(파랑은 밤하늘 위에서 안 보임)
          img.data.set([...SKY_RGB, Math.round(o.v[i] * SKY_ALPHA)], i * 4);
        }
        return createImageBitmap(img).then(b => ({ img: b, edge: skyEdge(o.v, o.w, o.h), w: o.w, h: o.h }));
      })
      .then(b => {
        setSky(b);
        loaded.current?.();
      })
      .catch(e => {
        setSky(null);
        report.current(tr(`하늘 지도를 못 받았어요: ${String(e)}`, `Couldn't load the sky mask: ${String(e)}`));
      });
  }, [on, flk, rev, loaded, report]);
  return sky;
}

/** 지금 장 깜빡임 칸 값 */
function useCells(on: boolean, t: number, flk: unknown, rev: number, report: Cb<(m: string) => void>) {
  const [cells, setCells] = useState<Cells | null>(null);
  useEffect(() => {
    if (!on) return setCells(null);
    invoke<Cells>("cells_at", { t })
      .then(setCells)
      .catch(e => {
        setCells(null);
        report.current(tr(`깜빡임 칸을 못 받았어요: ${String(e)}`, `Couldn't load the flicker cells: ${String(e)}`));
      });
  }, [on, t, flk, rev, report]);
  return cells;
}

/** 노이즈 재는 곳은 겹친 장에서 재서 설정이 바뀌면 다시 받음(뒤쪽이 기억한 겹친 장을 씀) */
function useSpots(on: boolean, t: number, flk: unknown, rev: number, settings: Settings | undefined, report: Cb<(m: string) => void>) {
  const [spots, setSpots] = useState<Spots | null>(null);
  const sKey = JSON.stringify(settings ?? {});
  useEffect(() => {
    if (!on) return setSpots(null);
    noiseSpots(t, JSON.parse(sKey))
      .then(o => {
        const img = new ImageData(o.w, o.h);
        for (let i = 0; i < o.v.length; i++) if (o.v[i]) img.data.set([...SPOT_RGB, 170], i * 4);
        return createImageBitmap(img).then(b => ({ img: b, w: o.w, h: o.h }));
      })
      .then(setSpots)
      .catch(e => {
        setSpots(null);
        report.current(tr(`노이즈 재는 곳을 못 받았어요: ${String(e)}`, `Couldn't load the noise sample areas: ${String(e)}`));
      });
  }, [on, t, flk, rev, sKey, report]);
  return spots;
}

/** 노이즈 재는 곳: 칸 하나하나가 보이게(번지지 않게). 칸 = 8×8 화소, 끝에 남는 줄·칸은 안 잼 */
const drawSpots =
  (spots: Spots): Draw =>
  (ctx, map) => {
    const [x0, y0] = map(0, 0),
      [x1, y1] = map(spots.w * 8, spots.h * 8);
    ctx.save();
    ctx.imageSmoothingEnabled = false;
    ctx.drawImage(spots.img, x0, y0, x1 - x0, y1 - y0);
    ctx.restore();
  };

/** 하늘 지도 + 경계선(확대해도 같은 굵기) */
const drawSky =
  (sky: Sky, iw: number, ih: number): Draw =>
  (ctx, map) => {
    const [x0, y0] = map(0, 0),
      [x1, y1] = map(iw, ih);
    ctx.drawImage(sky.img, x0, y0, x1 - x0, y1 - y0);
    const k = (x1 - x0) / sky.w;
    ctx.save();
    ctx.translate(x0, y0);
    ctx.scale(k, (y1 - y0) / sky.h);
    ctx.lineJoin = "round";
    ctx.strokeStyle = "rgba(0,0,0,.6)";
    ctx.lineWidth = 4 / k;
    ctx.stroke(sky.edge);
    ctx.strokeStyle = EDGE_COLOR;
    ctx.lineWidth = 2 / k;
    ctx.stroke(sky.edge);
    ctx.restore();
  };

/** 깜빡임 칸: 고친 양이 클수록 진하게(밝게 = 주황, 어둡게 = 파랑) + 칸이 넓으면 숫자 */
const drawCells =
  (cells: Cells, iw: number, ih: number): Draw =>
  (ctx, map) => {
    const { gy, gx } = cells;
    ctx.save();
    ctx.font = "600 12px 'Pretendard Variable', sans-serif";
    ctx.textAlign = "center";
    for (let r = 0; r < gy; r++)
      for (let q = 0; q < gx; q++) {
        const [a, b] = map((q * iw) / gx, (r * ih) / gy),
          [c2, d] = map(((q + 1) * iw) / gx, ((r + 1) * ih) / gy);
        const g = cells.v[r * gx + q],
          pc = (g - 1) * 100;
        ctx.fillStyle = `rgba(${(pc >= 0 ? FLK_UP_RGB : FLK_DOWN_RGB).join(",")},${Math.min(0.55, Math.abs(pc) / 6)})`;
        ctx.fillRect(a, b, c2 - a, d - b);
        ctx.strokeStyle = "rgba(255,255,255,.35)";
        ctx.strokeRect(a, b, c2 - a, d - b);
        if (c2 - a > 34) {
          ctx.fillStyle = "#fff";
          ctx.fillText(`${pc >= 0 ? "+" : ""}${pc.toFixed(1)}%`, (a + c2) / 2, (b + d) / 2 + 4);
        }
      }
    ctx.restore();
  };

/** flk(깜빡임 자료)가 새로 오거나 rev(하늘 본 고침)가 바뀌면 다시 받음. 새 하늘 그림이 올 때까지 앞 그림을 둠(붓질 뒤 깜빡이지 않게).
 *  받기 실패는 onErr 로 알림(아무것도 안 뜨는 것과 구별되게) */
export function useOverlay(
  kind: Ov,
  t: number,
  iw: number,
  ih: number,
  flk: unknown,
  rev: number,
  onErr: (m: string) => void,
  onSky?: () => void,
  settings?: Settings,
): Draw | undefined {
  const loaded = useRef(onSky);
  const report = useRef(onErr);
  useEffect(() => {
    loaded.current = onSky;
    report.current = onErr;
  }, [onSky, onErr]);
  const sky = useSkyImage(kind === "sky", flk, rev, loaded, report);
  const cells = useCells(kind === "cells", t, flk, rev, report);
  const spots = useSpots(kind === "noise", t, flk, rev, settings, report);

  if (kind === "noise" && spots) return drawSpots(spots);
  if (kind === "sky" && sky) return drawSky(sky, iw, ih);
  if (kind === "cells" && cells && cells.v.length === cells.gy * cells.gx) return drawCells(cells, iw, ih);
  return undefined;
}

// 하늘 지도 0.5 등고선(marching squares): 화소 가운데 = (i + 0.5), 칸 안에서 직선 보간
function skyEdge(v: Uint8Array, w: number, h: number): Path2D {
  const p = new Path2D(),
    T = 128;
  const at = (a: number, b: number) => (T - a) / (b - a);
  for (let y = 0; y + 1 < h; y++)
    for (let x = 0; x + 1 < w; x++) {
      const a = v[y * w + x],
        b = v[y * w + x + 1],
        c = v[(y + 1) * w + x + 1],
        d = v[(y + 1) * w + x];
      const pts: [number, number][] = [];
      if (a >= T !== b >= T) pts.push([x + at(a, b), y]);
      if (b >= T !== c >= T) pts.push([x + 1, y + at(b, c)]);
      if (d >= T !== c >= T) pts.push([x + at(d, c), y + 1]);
      if (a >= T !== d >= T) pts.push([x, y + at(a, d)]);
      for (let i = 0; i + 1 < pts.length; i += 2) {
        p.moveTo(pts[i][0] + 0.5, pts[i][1] + 0.5);
        p.lineTo(pts[i + 1][0] + 0.5, pts[i + 1][1] + 0.5);
      }
    }
  return p;
}
