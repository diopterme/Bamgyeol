// 정렬·섞기 ⓘ 애니메이션이 같이 쓰는 무대: 위 = 연속 7장 줄, 아래 = 큰 그림 + 확대경.
// 사진은 모두 진짜(public/help/story, lab/make_story_pics.py).
import { HC, type Stage } from "./helppics";
import { KO, t } from "./i18n";

export const N = 7,
  ME = 3;
export const TOP = 69, // 7장 줄 높이(큰 그림이 시작하는 자리)
  PIC_H = 405;
export const SCENE_H = TOP + PIC_H;
const THUMB_W = 96,
  THUMB_H = 54,
  THUMB_GAP = 102;
export const pic = (name: string) => `/help/story/${name}.webp`;
export const seven = (name: string, tail = "") => Array.from({ length: N }, (_, i) => `${name}_${i}${tail}`);

/** 그림을 다 받은 뒤 시작(받는 중에 움직이면 빈 칸이 보임). 그 사이 카드를 닫았으면 wait 가 멈춤 */
export async function preload(s: Stage, names: string[]) {
  await Promise.allSettled(
    names.map(n => {
      const im = new Image();
      im.src = pic(n);
      return im.decode();
    }),
  );
  await s.wait(0);
}
export const setOp = (e: Element, v: number) => e.setAttribute("opacity", String(v));

/** 같은 자리에 포갠 그림 묶음 */
export class Layers {
  readonly imgs: Element[];
  constructor(s: Stage, parent: Element, names: string[], at: Record<string, string | number>) {
    this.imgs = names.map(n => s.el("image", { href: pic(n), preserveAspectRatio: "none", opacity: 0, ...at }, parent));
  }
  /** i 번째 한 장만 */
  only(i: number) {
    this.imgs.forEach((e, k) => setOp(e, k === i ? 1 : 0));
  }
  /** 앞에서 n 장의 평균(k 번째를 1/k 로 덮으면 딱 평균) */
  mean(n: number) {
    this.imgs.forEach((e, k) => setOp(e, k < n ? 1 / (k + 1) : 0));
  }
}

type Strip = { on: (i: number) => void; tag: (i: number, text: string, color?: string) => void };
/** 위 줄: 7장 작은 그림. me = 이 장 번호, label = 이름을 따로 붙일 때 */
export function strip(s: Stage, names: string[], me = ME, label?: (i: number) => string): Strip {
  const cells = names.map((n, i) => {
    const x = 6 + i * THUMB_GAP,
      d = i - me;
    s.el("image", { href: pic(n), x, y: 4, width: THUMB_W, height: THUMB_H });
    const name = label ? label(i) : d === 0 ? t("이 장", "This frame") : d < 0 ? t(`${-d}장 전`, `${-d} before`) : t(`${d}장 뒤`, `${d} after`);
    s.el("rect", { x, y: 42, width: THUMB_W, height: 16, fill: "#000b" });
    s.txt(name, { x: x + THUMB_W / 2, y: 54, "text-anchor": "middle", "font-size": 11.5, fill: d === 0 ? HC.WARN : "#e2e8f5" });
    const box = s.el("rect", {
      x,
      y: 4,
      width: THUMB_W,
      height: THUMB_H,
      fill: "none",
      stroke: d === 0 ? HC.WARN : "#3a4152",
      "stroke-width": d === 0 ? 2.5 : 1,
    });
    const bg = s.el("rect", { x: x + THUMB_W / 2 - 25, y: 12, width: 50, height: 22, rx: 11, fill: "#000c", opacity: 0 });
    const tag = s.txt("", { x: x + THUMB_W / 2, y: 28, "text-anchor": "middle", "font-size": 14 });
    return { box, bg, tag, me: d === 0 };
  });
  return {
    on: at =>
      cells.forEach((c, i) => {
        c.box.setAttribute("stroke", i === at ? "#fff" : c.me ? HC.WARN : "#3a4152");
        c.box.setAttribute("stroke-width", i === at ? "4" : c.me ? "2.5" : "1");
      }),
    tag: (i, text, color = HC.OK) => {
      cells[i].tag.textContent = text;
      cells[i].tag.setAttribute("fill", color);
      setOp(cells[i].bg, text ? 1 : 0);
    },
  };
}

/** 아래 큰 그림 자리(0,0 = 그림 왼쪽 위) */
export function stageBox(s: Stage, top = TOP) {
  const clip = s.el("clipPath", { id: "sc-big" }, s.el("defs"));
  s.el("rect", { width: 720, height: PIC_H }, clip);
  return s.el("g", { "clip-path": "url(#sc-big)" }, s.el("g", { transform: `translate(0,${top})` }));
}

export type Lens = { g: Element; pics: Element; r: number };
/** 확대경: from 자리를 (x, y) 동그라미에 크게. pics 안에 그림을 넣음 */
export function lens(s: Stage, parent: Element, id: string, from: number[], x: number, y: number, r: number, label: string): Lens {
  const g = s.el("g", {}, parent);
  const small = 13,
    d = Math.hypot(x - from[0], y - from[1]),
    ux = (x - from[0]) / d,
    uy = (y - from[1]) / d;
  s.el("circle", { cx: from[0], cy: from[1], r: small, fill: "none", stroke: "#fff", "stroke-width": 2 }, g);
  s.el("line", { x1: from[0] + ux * small, y1: from[1] + uy * small, x2: x - ux * r, y2: y - uy * r, stroke: "#fff", "stroke-width": 1.5, opacity: 0.8 }, g);
  const clip = s.el("clipPath", { id }, g);
  s.el("circle", { cx: x, cy: y, r }, clip);
  const pics = s.el("g", { "clip-path": `url(#${id})` }, g);
  s.el("circle", { cx: x, cy: y, r, fill: "none", stroke: "#fff", "stroke-width": 3 }, g);
  const w = 20 + label.length * (KO ? 13 : 8);
  s.el("rect", { x: x - w / 2, y: y + r - 14, width: w, height: 24, rx: 12, fill: "#000d" }, g);
  s.txt(label, { x, y: y + r + 3, "text-anchor": "middle", "font-size": 13 }, g);
  return { g, pics, r };
}
export const lensAt = (x: number, y: number, r: number) => ({ x: x - r, y: y - r, width: 2 * r, height: 2 * r });

/** 왼쪽 위 이름표 */
export function badge(s: Stage, parent: Element) {
  const bg = s.el("rect", { x: 12, y: 12, height: 32, rx: 8, fill: "#000c", opacity: 0 }, parent);
  const tx = s.txt("", { x: 24, y: 34, "font-size": 16 }, parent) as SVGTextElement;
  return (text: string, color = "#fff") => {
    tx.textContent = text;
    tx.setAttribute("fill", color);
    bg.setAttribute("width", String(tx.getComputedTextLength() + 24));
    setOp(bg, text ? 1 : 0);
  };
}
