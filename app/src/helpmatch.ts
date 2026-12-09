// 정렬 방법 ⓘ 대본: 움직임 정렬(별 정렬은 helpstar.ts). 진짜 연속 7장을 그냥 겹친 것 → 맞추는 법 → 맞춰 겹친 것.
import { HC, fadeIn, type Stage } from "./helppics";
import { Layers, N, PIC_H, badge, lens, lensAt, pic, preload, setOp, seven, stageBox, strip } from "./helpscene";
import { alignStar } from "./helpstar";
import type { Chapter } from "./helpstories";
import { t } from "./i18n";
import { MOVE } from "./storydata";

const { RED, OK, WARN } = HC;
const R = 64,
  LX = 628; // 확대경 반지름·가로 자리
const full = { width: 720, height: PIC_H };

/** 7장 줄 + 큰 그림 + 확대경 둘(별·땅). extra = 겹친 뒤 그림 이름들(큰 그림·확대경에 같이) */
async function scene(s: Stage, name: string, at: { s: number[]; g: number[] }, extra: string[], ys: [number, number]) {
  const names = [...seven(name), ...extra.map(e => `${name}_${e}`)];
  await preload(s, [...names, ...names.map(n => n + "_s"), ...names.map(n => n + "_g")]);
  const row = strip(s, seven(name)),
    big = stageBox(s);
  const all = new Layers(s, big, seven(name), full);
  const over = extra.map(e => s.el("image", { href: pic(`${name}_${e}`), ...full, opacity: 0 }, big));
  const marks = s.el("g", {}, big);
  const ls = lens(s, big, "hm-ls", at.s, LX, ys[0], R, t("별 확대", "Stars, zoomed"));
  const lg = lens(s, big, "hm-lg", at.g, LX, ys[1], R, t("땅 확대", "Ground, zoomed"));
  const star = new Layers(s, ls.pics, seven(name, "_s"), lensAt(LX, ys[0], R)),
    ground = new Layers(s, lg.pics, seven(name, "_g"), lensAt(LX, ys[1], R));
  const tops = extra.map((e, i) => [
    over[i],
    s.el("image", { href: pic(`${name}_${e}_s`), ...lensAt(LX, ys[0], R), opacity: 0 }, ls.pics),
    s.el("image", { href: pic(`${name}_${e}_g`), ...lensAt(LX, ys[1], R), opacity: 0 }, lg.pics),
  ]);
  return { row, big, all, star, ground, tops, marks, say: badge(s, big) };
}
type Sc = Awaited<ReturnType<typeof scene>>;

/** 7장을 차례로 넘겨 봄 */
async function flip(s: Stage, c: Sc, loops: number) {
  for (let k = 0; k < loops * N; k++) {
    [c.all, c.star, c.ground].forEach(l => l.only(k % N));
    c.row.on(k % N);
    await s.wait(k < N ? 330 : 200);
  }
  c.row.on(-1);
}
/** 맞추지 않고 한 장씩 겹침 */
async function pile(s: Stage, c: Sc) {
  for (let n = 1; n <= N; n++) {
    [c.all, c.star, c.ground].forEach(l => l.mean(n));
    c.row.on(n - 1);
    c.say(t(`안 맞추고 ${n}장 겹침`, `${n} stacked, not aligned`), RED);
    await s.wait(n < 3 ? 500 : 300);
  }
  c.row.on(-1);
}
/** 확대경 속 7장을 한자리로 모음. shift(i) = i 번째 장이 옮겨 갈 거리(확대경 px) */
function gather(l: Layers, shift: (i: number) => number[], v: number) {
  l.imgs.forEach((e, i) => {
    const [x, y] = shift(i);
    e.setAttribute("transform", `translate(${x * v},${y * v})`);
  });
}

// ---------------- 움직임 정렬 ----------------
const BOOST = 11; // 화살표 = 실제 움직임의 BOOST 배
const flowAt = ([x, y]: number[]) => MOVE.flow.reduce((a, b) => (Math.hypot(b[0] - x, b[1] - y) < Math.hypot(a[0] - x, a[1] - y) ? b : a));
/** 잰 값 = 이 장 → 3장 뒤. 사이 장은 장 수만큼 나눔 */
const moveShift = (at: number[], span: number) => (i: number) => {
  const [, , dx, dy] = flowAt(at);
  return [dx, dy].map(v => ((-v * (i - 3)) / 3) * ((2 * R) / span));
};
function patches(s: Stage, parent: Element) {
  const grid = s.el("g", { stroke: "#ffffff55", "stroke-width": 1, opacity: 0 }, parent);
  for (let i = 1; i < 12; i++) s.el("line", { x1: i * 60, x2: i * 60, y1: 0, y2: PIC_H }, grid);
  for (let i = 1; i < 7; i++) s.el("line", { x1: 0, x2: 720, y1: (i * PIC_H) / 7, y2: (i * PIC_H) / 7 }, grid);
  const mk = s.el("marker", { id: "hm-ar", viewBox: "0 0 10 10", refX: 7, refY: 5, markerWidth: 4.5, markerHeight: 4.5, orient: "auto" }, parent);
  s.el("path", { d: "M0,0 L10,5 L0,10 z", fill: WARN }, mk);
  const arrows = MOVE.flow.map(([x, y]) =>
    s.el("line", { x1: x, y1: y, x2: x, y2: y, stroke: WARN, "stroke-width": 2.6, "marker-end": "url(#hm-ar)", opacity: 0 }, parent),
  );
  const grow = (v: number) =>
    MOVE.flow.forEach(([x, y, dx, dy], i) => {
      const k = BOOST * v;
      arrows[i].setAttribute("x2", String(x + dx * k));
      arrows[i].setAttribute("y2", String(y + dy * k));
      setOp(arrows[i], Math.hypot(dx, dy) * BOOST > 5 ? Math.min(1, v * 3) : 0);
    });
  return { grid, arrows, grow };
}

async function alignMotion(s: Stage) {
  const at = MOVE.lens as { s: number[]; g: number[] };
  const c = await scene(s, "move", at, ["done"], [146, 288]);
  s.say(
    t(
      `카메라를 움직이면서 찍은 7장이에요. 땅은 옆으로, 별은 아래로 <span class="y">서로 다르게</span> 움직여요.`,
      `These 7 photos were taken with a moving camera. <span class="y">The ground moves sideways and the stars move down</span>.`,
    ),
  );
  await flip(s, c, 3);
  s.say(t(`그대로 겹치면 <span class="r">별도 땅도 번져요.</span>`, `Stacked as they are, <span class="r">the stars and the ground both smear</span>.`));
  await pile(s, c);
  await s.wait(1800);

  c.say(t("움직임 정렬", "Motion align"), OK);
  const p = patches(s, c.marks);
  s.say(
    t(
      `움직임 정렬은 사진을 작은 조각으로 나눠 <span class="y">조각마다 움직인 거리</span>를 재요.`,
      `Motion align splits the photo into small patches and measures <span class="y">how far each patch moved</span>.`,
    ),
  );
  await fadeIn(s, p.grid, 600);
  await s.tween(1500, p.grow);
  await s.wait(700);
  s.say(
    t(
      `잰 거리만큼 조각을 되돌려 놓고 겹쳐요. 화살표는 보기 쉽게 ${BOOST}배 길게 그렸어요.`,
      `It moves each patch back by that distance and stacks them. The arrows are drawn ${BOOST}x longer than the real motion.`,
    ),
  );
  await s.wait(1600);
  await s.tween(2400, v => {
    gather(c.star, moveShift(at.s, MOVE.span.s), v);
    gather(c.ground, moveShift(at.g, MOVE.span.g), v);
    p.grow(1 - v);
  });
  s.say(
    t(
      `<span class="g">별도 땅도 또렷해졌어요.</span> 흘러가는 구름도 따라가지만 별 정렬보다 조금 느려요.`,
      `<span class="g">The stars and the ground are sharp now</span>. It can follow drifting clouds too, but it's a little slower than Star align.`,
    ),
  );
  await s.tween(900, v => {
    c.tops[0].forEach(e => setOp(e, v));
    setOp(p.grid, 1 - v);
  });
}

export const alignCh: Chapter[] = [
  [t("별 정렬", "Star align"), alignStar],
  [t("움직임 정렬", "Motion align"), alignMotion],
];
