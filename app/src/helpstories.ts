// ⓘ 카드 그림 대본(정렬 방법·하늘 확인·노이즈 크기·깜빡임 재기). 폭 720.
// 항목마다 따로 대본 = 눌러서 그 항목만 봄(차례로 이어 보면 다시 볼 때 불편).
import type { Stage } from "./helppics";
import { t } from "./i18n";

export type Chapter = [string, (s: Stage) => Promise<void>];

const RED = "#ff3b30",
  ORANGE = "#e8913a",
  OK = "#34c18a",
  AC = "#3b82f6",
  WARN = "#f3c64f";
type P = number[];
type M = { tx: number; ty: number; a: number };

const seeded = (seed: number) => () => (seed = (seed * 16807) % 2147483647) / 2147483647;
const poly = (p: P[]) => "M" + p.map(q => q.join(",")).join(" L");
const ridgeAt = (R: P[], x: number) => {
  for (let i = 1; i < R.length; i++)
    if (x <= R[i][0]) {
      const [a, b] = [R[i - 1], R[i]];
      return a[1] + ((b[1] - a[1]) * (x - a[0])) / (b[0] - a[0]);
    }
  return R[R.length - 1][1];
};
/** 능선 위(여유 gap)에만 별 */
const starsAbove = (R: P[], n: number, seed: number, maxY: number, avoid?: (x: number, y: number) => boolean) => {
  const rnd = seeded(seed),
    out: P[] = [];
  while (out.length < n) {
    const x = rnd() * 720,
      y = 12 + rnd() * maxY;
    if (y < ridgeAt(R, x) - 18 && !avoid?.(x, y)) out.push([x, y, 1.6 + rnd() * 2]);
  }
  return out;
};

function skyGradient(s: Stage, defs: Element) {
  const lg = s.el("linearGradient", { id: "hs-grad", x1: 0, y1: 0, x2: 0, y2: 1 }, defs);
  s.el("stop", { offset: 0, "stop-color": "#0a1230" }, lg);
  s.el("stop", { offset: 1, "stop-color": "#1f2f62" }, lg);
}
const setT = (e: Element, x: number, y: number) => e.setAttribute("transform", `translate(${x},${y})`);

// ---------------- 1. 정렬 방법 ----------------
// 진짜 사진처럼 칠한 밤 풍경 두 장을 겹침: 어긋나면 두 겹, 맞으면 한 겹(선과 점만으로는 알아보기 어려움)
const A_R = [
  [0, 250],
  [60, 232],
  [120, 246],
  [190, 214],
  [260, 238],
  [330, 222],
  [400, 246],
  [470, 210],
  [540, 236],
  [610, 220],
  [680, 240],
  [720, 230],
];
const A_HILLS = [
  [
    [0, 300],
    [120, 284],
    [260, 306],
    [400, 290],
    [560, 312],
    [720, 296],
  ],
  [
    [0, 352],
    [160, 338],
    [330, 360],
    [500, 344],
    [720, 358],
  ],
];
const A_FILLS = ["#0a0f26", "#070b1c", "#03050c"];
const A_STARS = starsAbove(A_R, 46, 11, 190);
const A_LIGHTS: P[] = (() => {
  const r = seeded(5);
  return Array.from({ length: 14 }, () => [20 + r() * 680, 310 + r() * 80, 1.6 + r() * 1.4]);
})();
const CLOUD = [560, 96],
  A_CELL = 60;
const C = [360, 200];
const SKY: M = { tx: 24, ty: -5, a: 1.8 },
  GND: M = { tx: 18, ty: 4, a: 0 },
  CLD: M = { tx: -34, ty: 6, a: 0 };
const fwd = ([x, y]: P, m: M): P => {
  const r = (m.a * Math.PI) / 180,
    dx = x - C[0],
    dy = y - C[1];
  return [C[0] + dx * Math.cos(r) - dy * Math.sin(r) + m.tx, C[1] + dx * Math.sin(r) + dy * Math.cos(r) + m.ty];
};
/** 다음 장을 어긋난 자리(k=1)에서 맞는 자리(k=0)로 */
const off = (m: M, k: number) => `translate(${m.tx * k},${m.ty * k}) rotate(${m.a * k},${C[0]},${C[1]})`;
const near = (x: number, y: number) =>
  A_STARS.filter(st => st[2] > 2.6 && st[1] > 95).reduce((a, b) => (Math.hypot(b[0] - x, b[1] - y) < Math.hypot(a[0] - x, a[1] - y) ? b : a));

function alignDefs(s: Stage) {
  const defs = s.el("defs");
  skyGradient(s, defs);
  const glow = s.el("radialGradient", { id: "hs-glow" }, defs);
  s.el("stop", { offset: 0, "stop-color": "#fff", "stop-opacity": 0.45 }, glow);
  s.el("stop", { offset: 1, "stop-color": "#fff", "stop-opacity": 0 }, glow);
  const cl = s.el("radialGradient", { id: "hs-cl" }, defs);
  s.el("stop", { offset: 0, "stop-color": "#dfe6f7", "stop-opacity": 0.75 }, cl);
  s.el("stop", { offset: 0.6, "stop-color": "#c3cee8", "stop-opacity": 0.4 }, cl);
  s.el("stop", { offset: 1, "stop-color": "#c3cee8", "stop-opacity": 0 }, cl);
}
function paintStars(s: Stage, g: Element) {
  A_STARS.forEach(([x, y, r]) => {
    s.el("circle", { cx: x, cy: y, r: r * 1.9, fill: "url(#hs-glow)" }, g);
    s.el("circle", { cx: x, cy: y, r: r * 0.8, fill: "#fff" }, g);
  });
}
function paintGround(s: Stage, g: Element) {
  [A_R, ...A_HILLS].forEach((h, i) => s.el("path", { d: poly([[0, 400], ...h, [720, 400]]) + " Z", fill: A_FILLS[i] }, g));
  A_LIGHTS.forEach(([x, y, r]) => {
    s.el("circle", { cx: x, cy: y, r: r * 3.5, fill: WARN, opacity: 0.18 }, g);
    s.el("circle", { cx: x, cy: y, r, fill: "#ffe39a" }, g);
  });
}
function paintCloud(s: Stage, g: Element) {
  [
    [-46, 8, 74, 26],
    [0, -6, 84, 36],
    [50, 10, 66, 24],
  ].forEach(([dx, dy, rx, ry]) => s.el("ellipse", { cx: CLOUD[0] + dx, cy: CLOUD[1] + dy, rx, ry, fill: "url(#hs-cl)" }, g));
}
/** 이 장: 그대로 칠한 한 장 */
function paintPhoto(s: Stage, cloud: boolean) {
  s.el("rect", { width: 720, height: 400, fill: "url(#hs-grad)" });
  const g = s.el("g");
  paintStars(s, g);
  if (cloud) paintCloud(s, g);
  paintGround(s, g);
}
/** 동그라미 + 이름표. x,y = 동그라미 가운데 */
function callout(s: Stage, x: number, y: number, r: number, label: string, color = WARN) {
  const g = s.el("g");
  s.el("circle", { cx: x, cy: y, r, fill: "none", stroke: color, "stroke-width": 2.5, "stroke-dasharray": "7 5" }, g);
  const bg = s.el("rect", { y: y - r - 32, rx: 7, height: 26, fill: "#000c" }, g);
  const t = s.txt(label, { x, y: y - r - 14, "text-anchor": "middle", "font-size": 14, fill: color }, g) as SVGTextElement;
  const w = t.getComputedTextLength() + 18;
  bg.setAttribute("x", String(x - w / 2));
  bg.setAttribute("width", String(w));
  return g;
}
const fadeOut = (s: Stage, gs: Element[], ms = 350) => s.tween(ms, t => gs.forEach(g => g.setAttribute("opacity", String(1 - t))));

async function alignStar(s: Stage) {
  alignDefs(s);
  paintPhoto(s, false);
  const nextSky = s.el("g", { opacity: 0.65, transform: off(SKY, 1) });
  paintStars(s, nextSky);
  const st = near(400, 130),
    [fx, fy] = fwd(st, SKY);
  const c1 = callout(s, (st[0] + fx) / 2, (st[1] + fy) / 2, Math.hypot(fx - st[0], fy - st[1]) / 2 + 16, t("별이 두 겹", "Stars doubled"));
  const c2 = callout(s, 470, 218, 38, t("땅은 한 겹", "Ground is single"), OK);
  s.say(
    t(
      `사진 두 장을 겹쳤어요. <b>카메라가 가만있으면</b> 땅은 그대로이고, 별만 돌아가서 두 겹이에요.`,
      `Two photos are laid on top of each other. <b>If the camera stays still</b>, the ground stays put. Only the stars turn, so they look doubled.`,
    ),
  );
  await s.wait(2800);
  await fadeOut(s, [c1, c2]);
  const edge = s.el("path", {
    d: poly(A_R.map(([x, y]) => [x, y - 14])),
    stroke: WARN,
    "stroke-width": 2,
    "stroke-dasharray": "8 6",
    fill: "none",
    opacity: 0,
  });
  s.say(
    t(
      `<span class="y">경계선</span> 위 하늘만 별을 따라 돌려 맞춰요. 땅은 그대로 둬요.`,
      `Only the sky above the <span class="y">horizon line</span> is turned to follow the stars. The ground is left as is.`,
    ),
  );
  await s.tween(500, t => edge.setAttribute("opacity", String(t)));
  await s.tween(2000, t => nextSky.setAttribute("transform", off(SKY, 1 - t)));
  await fadeOut(s, [edge]);
  s.say(t(`별도 땅도 <b>한 겹으로 또렷해요</b>.`, `Stars and ground are both <b>sharp, in one layer</b>.`));
}

async function alignMotion(s: Stage) {
  alignDefs(s);
  paintPhoto(s, true);
  const layers: [Element, M][] = [
    [s.el("g", { opacity: 0.65 }), SKY],
    [s.el("g", { opacity: 0.6 }), CLD],
    [s.el("g", { opacity: 0.7 }), GND],
  ];
  paintStars(s, layers[0][0]);
  paintCloud(s, layers[1][0]);
  paintGround(s, layers[2][0]);
  const place = (k: number) => layers.forEach(([g, m]) => g.setAttribute("transform", off(m, k)));
  place(1);
  const c3 = callout(s, 190 + GND.tx / 2, 222, 38, t("땅도 두 겹", "Ground doubled too"));
  const c4 = callout(s, CLOUD[0] + CLD.tx / 2, CLOUD[1] + 4, 66, t("구름도 두 겹", "Clouds doubled too"));
  s.say(
    t(
      `<b>카메라도 구름도 움직이면</b> 별, 구름, 땅이 제각각 두 겹이에요.`,
      `<b>If both the camera and the clouds move</b>, the stars, clouds and ground are each doubled in a different way.`,
    ),
  );
  await s.wait(2800);
  await fadeOut(s, [c3, c4]);

  // 칸마다 어디로 갈지 화살표(구름·하늘·땅이 서로 다름)
  const defs = s.svg.querySelector("defs")!;
  const mk = s.el("marker", { id: "hs-ar", viewBox: "0 0 10 10", refX: 8, refY: 5, markerWidth: 5, markerHeight: 5, orient: "auto" }, defs);
  s.el("path", { d: "M0,0 L10,5 L0,10 z", fill: WARN }, mk);
  const grid = s.el("g", { stroke: "#ffffff2e", "stroke-dasharray": "3 4", fill: "none", opacity: 0 });
  for (let x = A_CELL; x < 720; x += A_CELL) s.el("line", { x1: x, x2: x, y1: 0, y2: 400 }, grid);
  for (let y = A_CELL; y < 400; y += A_CELL) s.el("line", { x1: 0, x2: 720, y1: y, y2: y }, grid);
  const arrows = s.el("g", { opacity: 0 });
  for (let y = 0; y < 400; y += A_CELL)
    for (let x = 0; x < 720; x += A_CELL) {
      const cx = x + A_CELL / 2,
        cy = y + A_CELL / 2;
      const m = cy > ridgeAt(A_R, cx) - 10 ? GND : Math.abs(cx - CLOUD[0]) < 120 && Math.abs(cy - CLOUD[1]) < 45 ? CLD : SKY;
      const [ax, ay] = fwd([cx, cy], m);
      s.el("line", { x1: ax, y1: ay, x2: cx, y2: cy, stroke: WARN, "stroke-width": 2, "marker-end": "url(#hs-ar)" }, arrows);
    }
  s.say(
    t(
      `사진을 작은 조각으로 나눠 <span class="y">조각마다 따로</span> 어디로 갔는지 찾아 맞춰요.`,
      `The photo is split into small patches. It finds where <span class="y">each patch</span> moved and lines it up on its own.`,
    ),
  );
  await s.tween(600, t => {
    grid.setAttribute("opacity", String(t));
    arrows.setAttribute("opacity", String(t));
  });
  await s.wait(1300);
  await s.tween(2000, t => place(1 - t));
  await s.tween(500, t => {
    arrows.setAttribute("opacity", String(1 - t));
    grid.setAttribute("opacity", String(1 - t));
  });
  s.say(
    t(`전부 <b>한 겹으로 또렷해요</b>. 대신 별 정렬보다 조금 느려요.`, `Everything is <b>sharp, in one layer</b>. But it's a little slower than Star align.`),
  );
}

export const alignCh: Chapter[] = [
  [t("별 정렬", "Star align"), alignStar],
  [t("움직임 정렬", "Motion align"), alignMotion],
];

// ---------------- 2. 하늘 확인 ----------------
const K_R = [
  [0, 230],
  [70, 205],
  [130, 222],
  [210, 180],
  [290, 214],
  [360, 196],
  [440, 226],
  [520, 200],
  [600, 224],
  [660, 206],
  [720, 218],
];
const K_STARS = starsAbove(K_R, 60, 3, 200);
const HOLE = [500, 160],
  PATCH = [210, 262];

function cursor(s: Stage, label: string, shape: (g: Element) => void) {
  const g = s.el("g", { opacity: 0 });
  shape(g);
  s.txt(label, { y: -32, "text-anchor": "middle", "font-size": 14, fill: "#fff", stroke: "#000", "stroke-width": 3, "paint-order": "stroke" }, g);
  return g;
}
/** 커서를 지그재그로 문지르며 지나간 자리에 동그라미를 찍음(붓 = 흰, 지우개 = 검정 → 가림판) */
async function rub(s: Stage, cur: Element, mask: Element, color: string, at: (t: number) => P, ms: number) {
  let last: P = [-99, -99];
  await s.tween(ms, t => {
    const [x, y] = at(t);
    setT(cur, x, y);
    if (Math.hypot(x - last[0], y - last[1]) > 5) {
      s.el("circle", { cx: x, cy: y, r: 24, fill: color }, mask);
      last = [x, y];
    }
  });
}
async function pulse(s: Stage, e: Element, ms: number) {
  await s.tween(ms, t => e.setAttribute("opacity", String(0.35 + 0.65 * Math.abs(Math.sin(t * Math.PI * 3)))));
}

/** 밤 풍경 + 주황 칠. hole = 하늘인데 빠진 곳, patch = 산인데 칠한 곳, painted = 처음부터 칠해 둠 */
function skyBase(s: Stage, { hole, patch, painted }: { hole: boolean; patch: boolean; painted: boolean }) {
  const defs = s.el("defs");
  skyGradient(s, defs);
  s.el("rect", { width: 720, height: 360, fill: "url(#hs-grad)" });
  K_STARS.forEach(([x, y, r]) => s.el("circle", { cx: x, cy: y, r: r * 0.8, fill: "#fff" }));
  s.el("path", { d: poly([[0, 360], ...K_R, [720, 360]]) + " Z", fill: "#05080f" });
  const lr = seeded(9);
  for (let i = 0; i < 12; i++) s.el("circle", { cx: 20 + lr() * 680, cy: 280 + lr() * 70, r: 2 + lr() * 1.5, fill: WARN });

  const mHole = s.el("mask", { id: "hs-mh" }, defs);
  s.el("rect", { width: 720, height: 360, fill: "#fff" }, mHole);
  if (hole) s.el("circle", { cx: HOLE[0], cy: HOLE[1], r: 42, fill: "#000" }, mHole);
  const mPatch = s.el("mask", { id: "hs-mp" }, defs);
  s.el("rect", { width: 720, height: 360, fill: "#fff" }, mPatch);
  const sw = s.el("rect", { width: 720, height: painted ? 360 : 0 }, s.el("clipPath", { id: "hs-sw" }, defs));
  const tint = s.el("g", { "clip-path": "url(#hs-sw)", opacity: 0.5 });
  s.el("path", { d: poly([[0, 0], ...K_R, [720, 0]]) + " Z", fill: ORANGE, mask: "url(#hs-mh)" }, tint);
  if (patch) s.el("ellipse", { cx: PATCH[0], cy: PATCH[1], rx: 72, ry: 36, fill: ORANGE, mask: "url(#hs-mp)" }, tint);
  return { mHole, mPatch, sw };
}
const ringHole = (s: Stage) => s.el("circle", { cx: HOLE[0], cy: HOLE[1], r: 52, fill: "none", stroke: WARN, "stroke-width": 3, "stroke-dasharray": "8 6" });
const ringPatch = (s: Stage) =>
  s.el("ellipse", { cx: PATCH[0], cy: PATCH[1], rx: 84, ry: 48, fill: "none", stroke: WARN, "stroke-width": 3, "stroke-dasharray": "8 6" });

async function skyAuto(s: Stage) {
  const { sw } = skyBase(s, { hole: true, patch: true, painted: false });
  s.say(
    t(
      `누르면 별이 도는 곳을 찾아 하늘을 <span class="o">주황</span>으로 칠해요.`,
      `Press it and the app finds where the stars turn and paints that sky <span class="o">orange</span>.`,
    ),
  );
  await s.wait(900);
  await s.tween(1800, t => sw.setAttribute("height", String(360 * t)));
  await s.wait(500);
  const r1 = ringHole(s),
    r2 = ringPatch(s);
  s.say(
    t(
      `가끔 <span class="y">틀린 곳</span>이 생겨요. 틀린 곳은 붓이나 지우개로 고쳐요. 별이 잘 보이는 장에서 누르면 하늘을 더 잘 찾아요.`,
      `Sometimes it gets <span class="y">a spot wrong</span>. Fix those with the brush or eraser. Pressing it on a frame where the stars are easy to see finds the sky better.`,
    ),
  );
  await s.tween(1800, t => {
    const o = String(0.35 + 0.65 * Math.abs(Math.sin(t * Math.PI * 3)));
    r1.setAttribute("opacity", o);
    r2.setAttribute("opacity", o);
  });
}

async function skyBrush(s: Stage) {
  const { mHole } = skyBase(s, { hole: true, patch: false, painted: true });
  const ring = ringHole(s);
  s.say(t(`하늘인데 칠이 <b>빠진 곳</b>이 있어요.`, `Here is a patch of sky that <b>was missed</b>.`));
  await pulse(s, ring, 1500);
  const brush = cursor(s, t("붓", "Brush"), g => s.el("circle", { r: 24, fill: "none", stroke: "#fff", "stroke-width": 2 }, g));
  s.say(t(`<b>붓</b>으로 문지르면 하늘로 칠해져요.`, `Rub with the <b>brush</b> to paint it as sky.`));
  const z = (t: number): P => [HOLE[0] + 38 * Math.sin(t * Math.PI * 7), HOLE[1] - 38 + 76 * t];
  await s.tween(700, t => {
    brush.setAttribute("opacity", String(t));
    setT(brush, 680 + (z(0)[0] - 680) * t, 40 + (z(0)[1] - 40) * t);
  });
  await rub(s, brush, mHole, "#fff", z, 2000);
  await s.tween(400, t => {
    brush.setAttribute("opacity", String(1 - t));
    ring.setAttribute("opacity", String(1 - t));
  });
  s.say(t(`<b>칠해졌어요.</b> 틀린 곳만 고치면 돼요.`, `<b>Painted.</b> You only need to fix the wrong spots.`));
}

async function skyEraser(s: Stage) {
  const { mPatch } = skyBase(s, { hole: false, patch: true, painted: true });
  const ring = ringPatch(s);
  s.say(t(`산(땅)인데 <b>칠해진 곳</b>이 있어요.`, `Here is a patch of mountain (ground) that <b>got painted</b>.`));
  await pulse(s, ring, 1500);
  const eraser = cursor(s, t("지우개", "Eraser"), g =>
    s.el("rect", { x: -22, y: -22, width: 44, height: 44, rx: 6, fill: "#ffffff22", stroke: "#fff", "stroke-width": 2 }, g),
  );
  s.say(t(`<b>지우개</b>로 문지르면 칠이 지워져요.`, `Rub with the <b>eraser</b> to remove the paint.`));
  const z = (t: number): P => [PATCH[0] + 70 * Math.sin(t * Math.PI * 6), PATCH[1] - 30 + 60 * t];
  await s.tween(700, t => {
    eraser.setAttribute("opacity", String(t));
    setT(eraser, 680 + (z(0)[0] - 680) * t, 330 + (z(0)[1] - 330) * t);
  });
  await rub(s, eraser, mPatch, "#000", z, 2000);
  await s.tween(400, t => {
    eraser.setAttribute("opacity", String(1 - t));
    ring.setAttribute("opacity", String(1 - t));
  });
  s.say(t(`<b>지워졌어요.</b> 틀린 곳만 고치면 돼요.`, `<b>Erased.</b> You only need to fix the wrong spots.`));
}

export const skyCh: Chapter[] = [
  [t("자동으로 칠하기", "Auto paint"), skyAuto],
  [t("붓", "Brush"), skyBrush],
  [t("지우개", "Eraser"), skyEraser],
];

// ---------------- 3. 노이즈 크기 ----------------
const N_R = [
  [0, 262],
  [80, 240],
  [150, 256],
  [230, 222],
  [310, 248],
  [390, 232],
  [470, 258],
  [550, 236],
  [630, 252],
  [720, 240],
];
const PICK = { x: 430, y: 66, w: 132, h: 84 };
const N_STARS = starsAbove(N_R, 24, 21, 200, (x, y) => x > PICK.x - 10 && x < PICK.x + PICK.w + 10 && y > PICK.y - 10 && y < PICK.y + PICK.h + 10);
const BOX = 60,
  STEP = 66;

function grainLayer(s: Stage, seed: number) {
  const r = seeded(seed),
    g = s.el("g", {});
  for (let i = 0; i < 1500; i++)
    s.el("rect", { x: r() * 718, y: r() * 358, width: 2.4, height: 2.4, fill: r() < 0.5 ? "#8a9cc8" : "#0d1328", opacity: 0.55 }, g);
  return g;
}

function noiseBase(s: Stage) {
  const defs = s.el("defs");
  skyGradient(s, defs);
  s.el("rect", { width: 720, height: 360, fill: "url(#hs-grad)" });
  N_STARS.forEach(([x, y, r]) => s.el("circle", { cx: x, cy: y, r, fill: "#fff" }));
  s.el("path", { d: poly([[0, 360], ...N_R, [720, 360]]) + " Z", fill: "#05080f" });
  return grainLayer(s, 31);
}
/** 노이즈 크기 막대. 돌려주는 것 = 차는 부분 */
function noiseMeter(s: Stage, width: number, color: string) {
  const meter = s.el("g", {});
  s.el("rect", { x: 16, y: 300, width: 360, height: 46, rx: 10, fill: "#000c" }, meter);
  s.txt(t("노이즈 크기", "Noise level"), { x: 32, y: 329 }, meter);
  s.el("rect", { x: 140, y: 317, width: 220, height: 12, rx: 6, fill: "#ffffff26" }, meter);
  return s.el("rect", { x: 140, y: 317, width, height: 12, rx: 6, fill: color }, meter);
}
const AUTO_W = 130,
  HAND_W = 152;

async function noiseAuto(s: Stage) {
  const ga = noiseBase(s),
    gb = grainLayer(s, 47);
  gb.setAttribute("display", "none");
  s.say(
    t(
      `사진에는 <b>자글자글한 노이즈</b>가 있어요. 얼마나 센지 알아야 알맞게 지워요.`,
      `Photos have <b>grainy noise</b>. The app needs to know how strong it is to remove the right amount.`,
    ),
  );
  for (let i = 0; i < 14; i++) {
    await s.wait(120);
    ga.setAttribute("display", i % 2 ? "inline" : "none");
    gb.setAttribute("display", i % 2 ? "none" : "inline");
  }

  // 칸 나누기 → 별·땅 섞인 칸 빼기
  const boxes: { e: Element; good: boolean }[] = [];
  for (let y = 10; y + BOX < 300; y += STEP)
    for (let x = 12; x + BOX < 720; x += STEP) {
      if (y > ridgeAt(N_R, x + BOX / 2) + 20) continue;
      const star = N_STARS.some(([sx, sy]) => sx > x - 4 && sx < x + BOX + 4 && sy > y - 4 && sy < y + BOX + 4);
      const ground = y + BOX > Math.min(ridgeAt(N_R, x), ridgeAt(N_R, x + BOX / 2), ridgeAt(N_R, x + BOX)) - 4;
      const e = s.el("rect", {
        x,
        y,
        width: BOX,
        height: BOX,
        rx: 3,
        fill: "none",
        stroke: "#c9d3ee",
        "stroke-width": 2,
        "stroke-dasharray": "5 4",
        opacity: 0,
      });
      boxes.push({ e, good: !star && !ground });
    }
  s.say(t(`사진을 칸으로 나눠 봐요.`, `It splits the photo into boxes.`));
  await s.tween(700, t => boxes.forEach(b => b.e.setAttribute("opacity", String(t))));
  await s.wait(600);
  boxes.forEach(b => {
    b.e.setAttribute("stroke", b.good ? OK : RED);
    b.e.removeAttribute("stroke-dasharray");
    if (b.good) {
      b.e.setAttribute("fill", OK);
      b.e.setAttribute("fill-opacity", "0.18");
    }
  });
  s.say(
    t(
      `별이나 땅이 섞인 칸은 <span class="r">빼고</span>, 고른 하늘 칸(<span class="g">초록</span>)에서만 재요.`,
      `Boxes with stars or ground are <span class="r">skipped</span>. It measures only in plain sky boxes (<span class="g">green</span>).`,
    ),
  );
  await s.wait(900);
  await s.tween(800, t => boxes.forEach(b => !b.good && b.e.setAttribute("opacity", String(1 - t))));
  const fill = noiseMeter(s, 0, OK);
  s.say(t(`노이즈 크기를 알았어요. <b>이만큼</b> 지워요.`, `Now it knows the noise level. It removes <b>this much</b>.`));
  await s.tween(1200, t => fill.setAttribute("width", String(AUTO_W * t)));
}

async function noiseHand(s: Stage) {
  noiseBase(s);
  const fill = noiseMeter(s, AUTO_W, OK);
  s.say(
    t(
      `땅이 많이 잡히거나 결과가 이상할 때 써요. 별 없는 하늘에 <span class="b">네모</span>를 끌어요.`,
      `Use this when a lot of ground gets picked up or the result looks off. Drag a <span class="b">box</span> over sky with no stars.`,
    ),
  );
  await s.wait(1400);
  const rect = s.el("rect", { x: PICK.x, y: PICK.y, width: 0, height: 0, fill: AC, "fill-opacity": 0.15, stroke: AC, "stroke-width": 2.5 });
  const lab = s.txt(t("직접 잰 곳", "Your sample"), { x: PICK.x, y: PICK.y - 8, fill: AC, opacity: 0 });
  const arrow = s.el("path", { d: "M0 0 L0 20 L6 14 L10 23 L13 22 L9 13 L17 13 Z", fill: "#fff", stroke: "#000", "stroke-width": 1 });
  await s.tween(700, t => setT(arrow, 680 + (PICK.x - 680) * t, 20 + (PICK.y - 20) * t));
  await s.wait(300);
  await s.tween(1400, t => {
    rect.setAttribute("width", String(PICK.w * t));
    rect.setAttribute("height", String(PICK.h * t));
    setT(arrow, PICK.x + PICK.w * t, PICK.y + PICK.h * t);
  });
  lab.setAttribute("opacity", "1");
  fill.setAttribute("fill", AC);
  await s.tween(800, t => fill.setAttribute("width", String(AUTO_W + (HAND_W - AUTO_W) * t)));
  s.say(
    t(
      `<span class="b">파란 네모</span>에서 잰 값을 영상 전체에 써요.`,
      `The value measured in the <span class="b">blue box</span> is used for the whole video.`,
    ),
  );
}

export const noiseCh: Chapter[] = [
  [t("자동", "Auto"), noiseAuto],
  [t("직접 재기", "Measure by hand"), noiseHand],
];

// ---------------- 4. 깜빡임 재기 ----------------
const F_L = [0.62, 0.9, 0.5, 0.95, 0.58, 0.86, 0.45, 0.8, 0.6, 0.92];
const F_E = 0.74;
const F_R = [
  [0, 120],
  [40, 104],
  [80, 116],
  [130, 92],
  [180, 112],
  [250, 100],
  [250, 170],
  [0, 170],
];
const TX = (i: number) => 15 + i * 70,
  GX = (i: number) => 320 + i * 42,
  GY = (v: number) => 290 - v * 170;
const dark = (v: number) => String(Math.min(0.85, (1 - v) * 1.3));

/** 작은 밤 풍경(영상 칸·장 칸 같이 씀): 0,0 기준 250×170 → scale 로 줄임 */
function scene(s: Stage, parent: Element, scale: number) {
  const g = s.el("g", { transform: `scale(${scale})` }, parent);
  s.el("rect", { width: 250, height: 170, rx: 6 / scale, fill: "url(#hs-grad2)" }, g);
  [
    [30, 30],
    [90, 50],
    [150, 22],
    [210, 60],
    [60, 80],
    [190, 34],
  ].forEach(([x, y]) => s.el("circle", { cx: x, cy: y, r: 2.2, fill: "#fff" }, g));
  s.el("path", { d: poly(F_R) + " Z", fill: "#05080f" }, g);
  return s.el("rect", { width: 250, height: 170, rx: 6 / scale, fill: "#000" }, g);
}

function flickerBase(s: Stage) {
  const defs = s.el("defs");
  const lg = s.el("linearGradient", { id: "hs-grad2", x1: 0, y1: 0, x2: 0, y2: 1 }, defs);
  s.el("stop", { offset: 0, "stop-color": "#22357a" }, lg);
  s.el("stop", { offset: 1, "stop-color": "#6a86d6" }, lg);
  s.txt(t("영상", "Video"), { x: 20, y: 102, fill: "#8b98b9" });
  const bigDark = scene(s, s.el("g", { transform: "translate(20,110)" }), 1);
  bigDark.setAttribute("opacity", dark(F_L[0]));
  s.txt(t("장마다", "Each frame"), { x: 15, y: 16, fill: "#8b98b9", "font-size": 13 });
  const thumbs = F_L.map((v, i) => {
    const d = scene(s, s.el("g", { transform: `translate(${TX(i)},24)` }), 66 / 250);
    d.setAttribute("opacity", dark(v));
    return d;
  });
  s.el("line", { x1: 300, x2: 712, y1: 284, y2: 284, stroke: "#ffffff22" });
  s.txt(t("밝기", "Brightness"), { x: 300, y: 102, fill: "#8b98b9" });
  const line = s.el("polyline", { points: "", fill: "none", stroke: "#8b98b9", "stroke-width": 2.5, "stroke-linejoin": "round" });
  const graphLab = s.txt("", { x: 712, y: 102, "text-anchor": "end", fill: "#8b98b9", "font-size": 14 });
  return { bigDark, thumbs, line, graphLab };
}
const scanBox = (s: Stage) => s.el("rect", { y: 20, width: 74, height: 52, rx: 5, fill: "none", stroke: "#fff", "stroke-width": 2 });
const plotPts = (vs: number[]) => vs.map((v, i) => `${GX(i)},${GY(v)}`).join(" ");
const plotDot = (s: Stage, i: number, v: number) => s.el("circle", { cx: GX(i), cy: GY(v), r: 4, fill: "#8b98b9" });

async function flickerWhat(s: Stage) {
  const { bigDark } = flickerBase(s);
  const scan = scanBox(s);
  s.say(
    t(
      `타임랩스는 장마다 밝기가 조금씩 달라요. 이어 붙이면 영상이 <b>깜빡여요</b>.`,
      `In a timelapse, each frame is a little brighter or darker than the last. Put together, the video <b>flickers</b>.`,
    ),
  );
  for (let k = 0; k < 40; k++) {
    scan.setAttribute("x", String(TX(k % 10) - 4));
    bigDark.setAttribute("opacity", dark(F_L[k % 10]));
    await s.wait(170);
  }
}

async function flickerMeasure(s: Stage) {
  const { bigDark, line, graphLab } = flickerBase(s);
  const scan = scanBox(s);
  s.say(t(`장마다 밝기를 재서 줄로 그려요.`, `It measures each frame's brightness and draws it as a line.`));
  for (let i = 0; i < F_L.length; i++) {
    scan.setAttribute("x", String(TX(i) - 4));
    bigDark.setAttribute("opacity", dark(F_L[i]));
    plotDot(s, i, F_L[i]);
    line.setAttribute("points", plotPts(F_L.slice(0, i + 1)));
    await s.wait(320);
  }
  scan.remove();
  graphLab.textContent = t("원본", "Original");
  s.say(
    t(
      `줄이 들쭉날쭉한 만큼 영상이 깜빡여요. <b>미리 재 두면 완성본을 만들 때 다시 재지 않아요.</b>`,
      `The more jagged the line, the more the video flickers. <b>If you measure it ahead of time, it won't measure again when making the final output.</b>`,
    ),
  );
}

async function flickerEven(s: Stage) {
  const { bigDark, thumbs, line, graphLab } = flickerBase(s);
  const dots = F_L.map((v, i) => plotDot(s, i, v));
  line.setAttribute("points", plotPts(F_L));
  graphLab.textContent = t("원본", "Original");
  s.say(t(`잰 값으로 들쭉날쭉한 밝기를 <b>고르게</b> 펴요.`, `Using these values, it <b>evens out</b> the jagged brightness.`));
  await s.wait(1200);
  graphLab.textContent = t("맞춘 뒤", "After");
  graphLab.setAttribute("fill", AC);
  line.setAttribute("stroke", AC);
  dots.forEach(d => d.setAttribute("fill", AC));
  await s.tween(1600, t => {
    const vs = F_L.map(v => v + (F_E - v) * t);
    vs.forEach((v, i) => {
      thumbs[i].setAttribute("opacity", dark(v));
      dots[i].setAttribute("cy", String(GY(v)));
    });
    line.setAttribute("points", plotPts(vs));
  });
  bigDark.setAttribute("opacity", dark(F_E));
  s.say(t(`이제 영상이 <b>고르게</b> 나와요.`, `Now the video plays <b>evenly</b>.`));
  const ok = s.txt(t("깜빡임 없음 ✓", "No flicker ✓"), { x: 145, y: 310, "text-anchor": "middle", fill: OK, opacity: 0 });
  await s.tween(500, t => ok.setAttribute("opacity", String(t)));
}

export const flickerCh: Chapter[] = [
  [t("깜빡임이란", "What is flicker"), flickerWhat],
  [t("재기", "Measure"), flickerMeasure],
  [t("고르게 맞추기", "Even out"), flickerEven],
];
