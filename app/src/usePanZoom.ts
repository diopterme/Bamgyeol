// 미리보기 끌기·휠·두 손가락: 옮기기 · 확대 · 반반 선 끌기 · 붓 · 네모 · 누르는 동안 원본
import { useEffect, useRef, useState, type RefObject } from "react";
import type { View } from "./previewTiles";

export const ZMAX = 32;
const HOLD_MOVE = 4; // 이만큼(화면 화소) 넘게 끌면 원본 보기를 그치고 옮기기
const PINCH_GRACE = 300; // 붓 끌기 시작 뒤 이 안(ms)에 둘째 손가락이 오면 확대 하려던 것 = 첫 손가락 붓 자국 버림
const clampC = (v: number, n: number) => Math.max(0, Math.min(n, v));

export type Tools = {
  onBox?: (b: { x: number; y: number; w: number; h: number }) => void; // 있으면 끌기 = 네모 그리기(장 좌표)
  paint?: { r: number; on: (dabs: [number, number, number][], end: boolean, drop?: boolean) => void }; // 있으면 끌기 = 붓(r = 화면 화소, 붓 자국은 장 좌표·반지름, drop = 끄던 붓질 버림)
  onHold?: (down: boolean) => void; // 그림을 누르고 있는 동안 true. 끌기 시작하면 false = 옮기기
};
// 칸 크기·장 크기·배율(fit = 화면 맞춤, s = 지금), side = 나란히(칸 둘, 가운데 3px)
type Geo = { PW: number; PH: number; iw: number; ih: number; fit: number; s: number; side: boolean };
type Drag = { kind: "pan" | "split" | "box" | "paint"; x: number; y: number; v: View; t: number; held?: boolean };
type Band = { x0: number; y0: number; x1: number; y1: number };
type Box = RefObject<HTMLDivElement | null>;
type ToImg = (x: number, y: number) => number[];

/** 확대 z 로 바꿔도 장 좌표 (ix, iy) 가 칸 안 (px, py) 아래 그대로 */
function zoomKeeping(g: Geo, ix: number, iy: number, px: number, py: number, z: number): View {
  const ns = g.fit * z;
  return { z, cx: clampC(ix - (px - g.PW / 2) / ns, g.iw), cy: clampC(iy - (py - g.PH / 2) / ns, g.ih) };
}

/** 칸 안 좌표(나란히면 둘째 칸도 첫 칸 기준) */
const inPane = (g: Geo, x: number) => x % (g.side ? g.PW + 3 : g.PW);

const localXY = (box: Box, e: React.PointerEvent) => {
  const r = box.current!.getBoundingClientRect();
  return [e.clientX - r.left, e.clientY - r.top];
};

/** 붓: 앞 점에서 이 점까지 붓 지름의 1/3 간격으로 자국(장 좌표, 장 반지름) */
function dabsBetween(x: number, y: number, from: [number, number] | null, r: number, s: number, toImg: ToImg) {
  const n = from ? Math.max(1, Math.ceil(Math.hypot(x - from[0], y - from[1]) / (r / 3))) : 1;
  const out: [number, number, number][] = [];
  for (let i = 1; i <= n; i++) {
    const [px, py] = from ? [from[0] + ((x - from[0]) * i) / n, from[1] + ((y - from[1]) * i) / n] : [x, y];
    const [ix, iy] = toImg(px, py);
    out.push([ix, iy, r / s]);
  }
  return out;
}

/** 그린 네모: 화면 → 장 좌표, 장 안으로 자름 */
function bandBox(band: Band, toImg: ToImg, iw: number, ih: number) {
  const [ax, ay] = toImg(Math.min(band.x0, band.x1), Math.min(band.y0, band.y1));
  const [bx, by] = toImg(Math.max(band.x0, band.x1), Math.max(band.y0, band.y1));
  const x = Math.max(0, Math.round(ax)),
    y = Math.max(0, Math.round(ay));
  return { x, y, w: Math.min(iw, Math.round(bx)) - x, h: Math.min(ih, Math.round(by)) - y };
}

type DragCtx = {
  box: Box;
  g: Geo;
  tools: Tools;
  dabTo: (x: number, y: number, from: [number, number] | null) => void;
  setBand: (f: (b: Band | null) => Band | null) => void;
  setSplit: (p: number) => void;
  setView: (v: View) => void;
};

/** 끄는 중 한 걸음: 붓 · 네모 · 반반 선 · 옮기기(누르는 동안 원본은 조금 끌면 그침) */
function dragTo(e: React.PointerEvent, d: Drag, c: DragCtx) {
  if (d.kind === "paint") {
    const [x, y] = localXY(c.box, e);
    c.dabTo(x, y, [d.x, d.y]);
    d.x = x;
    d.y = y;
  } else if (d.kind === "box") {
    const [x, y] = localXY(c.box, e);
    c.setBand(b => (b ? { ...b, x1: x, y1: y } : b));
  } else if (d.kind === "split") {
    const r = c.box.current!.getBoundingClientRect();
    c.setSplit(Math.max(0, Math.min(100, ((e.clientX - r.left) / r.width) * 100)));
  } else {
    if (d.held && Math.hypot(e.clientX - d.x, e.clientY - d.y) > HOLD_MOVE) {
      d.held = false;
      c.tools.onHold?.(false);
    }
    const { s, iw, ih } = c.g;
    c.setView({ ...d.v, cx: clampC(d.v.cx - (e.clientX - d.x) / s, iw), cy: clampC(d.v.cy - (e.clientY - d.y) / s, ih) });
  }
}

/** 두 손가락: 벌리면 확대·옮기기(처음 가운데 아래 점이 가운데 아래 그대로). 다 떼야 새 끌기 */
function usePinch(box: Box, g: Geo, view: View, setView: (v: View) => void, toImg: ToImg) {
  const touches = useRef(new Map<number, [number, number]>()); // 닿아 있는 손가락(화면 좌표)
  const pinch = useRef<null | { d: number; ix: number; iy: number; z: number }>(null); // 처음 벌린 거리·가운데 아래 장 좌표
  // 두 손가락 가운데(칸 안 좌표)와 벌린 거리
  const pinchAt = () => {
    const [[ax, ay], [bx, by]] = [...touches.current.values()];
    const r = box.current!.getBoundingClientRect();
    return { px: inPane(g, (ax + bx) / 2 - r.left), py: (ay + by) / 2 - r.top, d: Math.hypot(ax - bx, ay - by) };
  };
  /** 누름: true 면 한 손가락 끌기를 시작하지 않음(두 번째 손가락 = 하던 끌기를 끝내고 확대·옮기기) */
  const down = (e: React.PointerEvent, endDrag: () => void) => {
    if (e.pointerType !== "touch") return false;
    touches.current.set(e.pointerId, [e.clientX, e.clientY]);
    if (touches.current.size === 2) {
      endDrag();
      const { px, py, d } = pinchAt();
      const [ix, iy] = toImg(px, py);
      pinch.current = { d: Math.max(1, d), ix, iy, z: view.z };
      box.current!.setPointerCapture(e.pointerId);
      return true;
    }
    return touches.current.size > 2;
  };
  /** 움직임: true 면 두 손가락 중(끌기 아님) */
  const move = (e: React.PointerEvent) => {
    if (touches.current.has(e.pointerId)) touches.current.set(e.pointerId, [e.clientX, e.clientY]);
    const pn = pinch.current;
    if (!pn) return false;
    if (touches.current.size !== 2 || g.fit <= 0) return true;
    const { px, py, d } = pinchAt();
    setView(zoomKeeping(g, pn.ix, pn.iy, px, py, Math.max(1, Math.min(ZMAX, (pn.z * d) / pn.d))));
    return true;
  };
  /** 뗌: true 면 두 손가락이었음 */
  const lift = (e: React.PointerEvent) => {
    touches.current.delete(e.pointerId);
    if (!pinch.current) return false;
    if (touches.current.size === 0) pinch.current = null; // 남은 한 손가락으로는 안 옮김(손을 다 떼야 새 끌기)
    return true;
  };
  return { down, move, lift };
}

/** 휠 = 커서 아래 점이 그대로 있게 확대(기본 동작 막으려고 passive 아닌 손잡이로 직접 붙임) */
function useWheelZoom(box: Box, g: Geo, view: View, setView: (v: View) => void) {
  useEffect(() => {
    const el = box.current!;
    const wheel = (e: WheelEvent) => {
      e.preventDefault();
      if (g.fit <= 0) return;
      const r = el.getBoundingClientRect();
      const px = inPane(g, e.clientX - r.left),
        py = e.clientY - r.top;
      const z = Math.max(1, Math.min(ZMAX, view.z * Math.exp(-e.deltaY * 0.0015)));
      setView(zoomKeeping(g, view.cx + (px - g.PW / 2) / g.s, view.cy + (py - g.PH / 2) / g.s, px, py, z));
    };
    el.addEventListener("wheel", wheel, { passive: false });
    return () => el.removeEventListener("wheel", wheel);
  });
}

export function usePanZoom(box: Box, g: Geo, view: View, setView: (v: View) => void, setSplit: (p: number) => void, tools: Tools) {
  const { PW, PH, iw, ih, s } = g;
  const drag = useRef<Drag | null>(null);
  const [hover, setHover] = useState<null | { x: number; y: number }>(null); // 붓 둘레(화면 좌표)
  const [band, setBand] = useState<Band | null>(null); // 그리는 중인 네모(화면 좌표)
  const [panning, setPanning] = useState(false);
  const toImg = (x: number, y: number) => [view.cx + (x - PW / 2) / s, view.cy + (y - PH / 2) / s];
  const dabTo = (x: number, y: number, from: [number, number] | null) => tools.paint!.on(dabsBetween(x, y, from, tools.paint!.r, s, toImg), false);
  const pinch = usePinch(box, g, view, setView, toImg);
  const onUp = () => {
    if (drag.current?.held) tools.onHold?.(false);
    if (drag.current?.kind === "paint") tools.paint?.on([], true);
    if (drag.current?.kind === "box" && band && tools.onBox) tools.onBox(bandBox(band, toImg, iw, ih));
    setBand(null);
    drag.current = null;
    setPanning(false);
  };
  // 둘째 손가락: 막 시작한 붓질은 확대 하려다 찍힌 것이라 버리고, 오래 끈 붓질은 그대로 끝냄
  const onPinch = (e: React.PointerEvent) => {
    const d = drag.current;
    if (d?.kind === "paint" && e.timeStamp - d.t < PINCH_GRACE) {
      tools.paint?.on([], true, true);
      drag.current = null;
    }
    onUp();
  };
  const onDown = (e: React.PointerEvent) => {
    if (pinch.down(e, () => onPinch(e))) return;
    const onDiv = (e.target as HTMLElement).classList.contains("dv");
    const kind = onDiv ? "split" : tools.paint ? "paint" : tools.onBox ? "box" : "pan";
    const [lx, ly] = localXY(box, e);
    drag.current = { kind, x: kind === "paint" ? lx : e.clientX, y: kind === "paint" ? ly : e.clientY, v: view, t: e.timeStamp };
    box.current!.setPointerCapture(e.pointerId);
    if (kind === "pan") setPanning(true);
    if (kind === "pan" && tools.onHold) {
      drag.current.held = true;
      tools.onHold(true);
    }
    if (kind === "box") setBand({ x0: lx, y0: ly, x1: lx, y1: ly });
    if (kind === "paint") dabTo(lx, ly, null);
  };
  const onMove = (e: React.PointerEvent) => {
    if (pinch.move(e)) return;
    if (tools.paint) {
      const [x, y] = localXY(box, e);
      setHover({ x, y });
    }
    if (drag.current) dragTo(e, drag.current, { box, g, tools, dabTo, setBand, setSplit, setView });
  };
  const onLift = (e: React.PointerEvent) => {
    if (!pinch.lift(e)) onUp();
  };
  useWheelZoom(box, g, view, setView);
  return { hover, setHover, band, panning, onDown, onMove, onLift };
}
