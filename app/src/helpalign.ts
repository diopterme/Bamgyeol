// 정렬 탭 손잡이 ⓘ 그림 대본: 찾는 거리·가만히 두는 정도(움직임 정렬). 폭 720 × 높이 340.
import { HC, fadeIn, type Stage } from "./helppics";
import { t } from "./i18n";
import type { Chapter } from "./helpstories";

const { RED, OK, WARN, SUB } = HC;
const H = 340,
  PX = 250,
  PY = 175,
  P = 56,
  AX = 230; // 조각 가운데·크기, AX = 자동 그림의 이 장 자리
const at = (e: Element, x: number, y: number) => e.setAttribute("transform", `translate(${x},${y})`);

function backdrop(s: Stage) {
  s.el("rect", { width: 720, height: H, fill: "#0f1a3d" });
  let seed = 7;
  const rnd = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
  for (let i = 0; i < 60; i++) s.el("circle", { cx: rnd() * 720, cy: rnd() * H, r: 0.8 + rnd() * 1.4, fill: "#e8e4c9", opacity: 0.7 });
}
function cloud(s: Stage, x: number, y: number, opacity: number) {
  const g = s.el("g", { opacity });
  for (const [cx, cy, r] of [
    [-40, 8, 26],
    [-8, -10, 34],
    [28, 4, 28],
    [56, 12, 18],
  ])
    s.el("circle", { cx, cy, r, fill: "#c9d2e6" }, g);
  at(g, x, y);
  return g;
}
const square = (s: Stage, x: number, y: number, color: string, w = 3) =>
  s.el("rect", { x: x - P / 2, y: y - P / 2, width: P, height: P, fill: "none", stroke: color, "stroke-width": w, rx: 4 });
function label(s: Stage, x: number, y: number, text: string, fill = SUB) {
  return s.txt(text, { x, y, "text-anchor": "middle", fill, "font-size": 14 });
}

// ---------------- 찾는 거리 ----------------
/** 옆 장 구름이 dx 만큼 감, 노란 네모(조각 둘레 half) 안에서만 찾음 */
async function search(s: Stage, half: number, dx: number, end: string) {
  backdrop(s);
  cloud(s, PX, PY, 1);
  const next = cloud(s, PX + dx, PY, 0.5);
  label(s, PX, PY - 60, t("이 장", "This frame"));
  const nl = label(s, PX + dx, PY - 60, t("옆 장", "Next frame"));
  s.say(t(`옆 장에서 구름이 오른쪽으로 움직였어요. 지금은 <b>두 겹</b>이에요.`, `In the next frame the cloud moved right. Now it looks <b>doubled</b>.`));
  await s.wait(2000);
  const box = s.el("rect", {
    x: PX - P / 2 - half,
    y: PY - P / 2 - Math.min(half, 110),
    width: P + 2 * half,
    height: P + 2 * Math.min(half, 110),
    fill: WARN,
    "fill-opacity": 0.08,
    stroke: WARN,
    "stroke-width": 2,
    "stroke-dasharray": "8 6",
    opacity: 0,
  });
  square(s, PX, PY, WARN);
  s.say(
    t(
      `<span class="y">노란 네모</span> 안에서만 이 조각과 닮은 자리를 찾아요.`,
      `It looks for a spot that matches this patch only inside the <span class="y">yellow box</span>.`,
    ),
  );
  await fadeIn(s, box, 400);
  await s.wait(900);
  const probe = square(s, PX, PY, "#ffffffaa", 2);
  const found = dx <= half;
  for (const [x, y] of [[-half, -20], [half * 0.5, 15], found ? [dx, 0] : [half, 0]]) {
    const [x0, y0] = [Number(probe.getAttribute("x")), Number(probe.getAttribute("y"))];
    await s.tween(500, t => {
      probe.setAttribute("x", String(x0 + (PX - P / 2 + x - x0) * t));
      probe.setAttribute("y", String(y0 + (PY - P / 2 + y - y0) * t));
    });
  }
  probe.setAttribute("stroke", found ? OK : RED);
  label(s, Number(probe.getAttribute("x")) + P / 2, PY + 52, found ? t("찾음", "Found") : t("못 찾음", "Not found"), found ? OK : RED);
  if (found) {
    await s.wait(500);
    await s.tween(1200, t => {
      at(next, PX + dx * (1 - t), PY);
      nl.setAttribute("opacity", String(1 - t));
    });
  }
  s.say(end);
}
export const reachCh: Chapter[] = [
  [
    t("좁게", "Narrow"),
    s =>
      search(
        s,
        70,
        150,
        t(
          `구름이 네모 밖으로 가서 <b>못 찾아요.</b> 그래서 <b>두 겹</b>으로 남아요.`,
          `The cloud moved outside the box, so it <b>can't be found</b>. It stays <b>doubled</b>.`,
        ),
      ),
  ],
  [
    t("넓게", "Wide"),
    s =>
      search(
        s,
        190,
        150,
        t(
          `멀리 간 구름도 찾아서 <b>한 겹</b>으로 맞춰요. 대신 조금 느려지고, 닮은 다른 자리를 잡을 수도 있어요.`,
          `It finds the cloud even when it moved far and lines it up into <b>one layer</b>. But it gets a little slower, and it may lock onto a different spot that just looks similar.`,
        ),
      ),
  ],
  [
    t("자동", "Auto"),
    async s => {
      backdrop(s);
      cloud(s, AX, PY, 1);
      for (const [dx, op, name] of [
        [80, 0.55, t("1장 옆", "1 frame away")],
        [170, 0.35, t("2장 옆", "2 frames away")],
      ] as const) {
        cloud(s, AX + dx, PY, op);
        label(s, AX + dx, PY + 66, name);
      }
      label(s, AX, PY - 60, t("이 장", "This frame"));
      s.say(t(`멀리 떨어진 장일수록 구름이 <b>더 많이</b> 움직여요.`, `The farther away a frame is, the <b>more</b> the cloud has moved.`));
      await s.wait(2000);
      for (const [half, w] of [
        [100, 2],
        [190, 2],
      ]) {
        const box = s.el("rect", {
          x: AX - P / 2 - half,
          y: PY - P / 2 - 90,
          width: P + 2 * half,
          height: P + 180,
          fill: "none",
          stroke: WARN,
          "stroke-width": w,
          "stroke-dasharray": "8 6",
          opacity: 0,
        });
        await fadeIn(s, box, 400);
      }
      s.say(
        t(
          `자동이면 <b>겹칠 장 수</b>에 맞춰, 가장 먼 장까지 찾을 만큼 네모를 정해요. 보통은 자동으로 둬요.`,
          `On Auto, the box size follows <b>frames to stack</b>, big enough to reach the farthest frame. Usually leave it on Auto.`,
        ),
      );
    },
  ],
];

// ---------------- 가만히 두는 정도 ----------------
const BX = [500, 610],
  BY = 300,
  BASE = 130,
  PER = 5; // 막대: 100 = BASE 높이, 1% = PER px
function noiseSky(s: Stage) {
  let seed = 3;
  const rnd = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
  for (let i = 0; i < 260; i++) s.el("rect", { x: 60 + rnd() * 380, y: 40 + rnd() * 270, width: 3, height: 3, fill: "#9fb0d8", opacity: 0.15 + rnd() * 0.35 });
}
/** 막대 두 개(그대로 / 밀어 봄)와 기준선, 밀면 true */
async function judge(s: Stage, better: number, pct: number) {
  const g = s.el("g");
  const bar = (i: number, v: number, name: string) => {
    const h = BASE + (v - 100) * PER;
    s.el("rect", { x: BX[i] - 40, y: BY - h, width: 80, height: h, rx: 4, fill: "#8fa3c9" }, g);
    s.txt(name, { x: BX[i], y: BY + 22, "text-anchor": "middle", fill: SUB, "font-size": 14 }, g);
    return h;
  };
  s.txt(t("잘 맞는 정도", "How well it matches"), { x: 555, y: 40, "text-anchor": "middle", fill: SUB, "font-size": 14 }, g);
  bar(0, 100, t("그대로", "Stay"));
  const h = bar(1, 100 + better, t("밀어 봄", "Shifted"));
  s.txt(`+${better}%`, { x: BX[1], y: BY - h - 8, "text-anchor": "middle" }, g);
  const ty = BY - BASE - pct * PER;
  s.el("line", { x1: 450, x2: 670, y1: ty, y2: ty, stroke: WARN, "stroke-width": 2.5, "stroke-dasharray": "8 5" }, g);
  s.txt(t(`${pct}% 넘어야 밂`, `Shifts only above ${pct}%`), { x: 455, y: ty - 8, fill: WARN, "font-size": 13 }, g);
  await fadeIn(s, g, 400);
  await s.wait(900);
  return better > pct;
}
async function stillNoise(s: Stage, pct: number) {
  backdrop(s);
  noiseSky(s);
  const piece = square(s, PX, PY, WARN);
  label(s, PX, PY + 52, t("빈 하늘 조각", "Empty sky patch"));
  s.say(
    t(`빈 하늘이에요. 노이즈 때문에 옆자리가 <b>1%</b> 더 잘 맞아 보여요.`, `This is empty sky. Because of noise, the spot next to it looks <b>1%</b> better.`),
  );
  await s.wait(1600);
  const moves = await judge(s, 1, pct);
  if (moves) {
    for (const dx of [5, -4, 3, -5, 0]) await s.tween(160, t => at(piece, dx * t, 0));
    s.say(t(`조금이라도 더 맞으면 밀어서, 빈 하늘이 <b>이리저리 흔들려요.</b>`, `It shifts for even a tiny gain, so the empty sky <b>wobbles around</b>.`));
  } else {
    s.say(
      t(
        `1%는 기준을 못 넘어서 <b>그대로 둬요.</b> 빈 하늘이 흔들리지 않아요.`,
        `1% doesn't clear the bar, so it <b>stays put</b>. The empty sky doesn't wobble.`,
      ),
    );
  }
}
async function stillCloud(s: Stage, pct: number, better: number, dx: number) {
  backdrop(s);
  cloud(s, PX, PY, 1);
  const next = cloud(s, PX + dx, PY, 0.5);
  square(s, PX, PY, WARN);
  s.say(t(`구름이 진짜 움직였어요. 옆자리가 <b>${better}%</b> 더 잘 맞아요.`, `The cloud really moved. The spot next to it matches <b>${better}%</b> better.`));
  await s.wait(1600);
  if (await judge(s, better, pct)) {
    await s.tween(900, t => at(next, PX + dx * (1 - t), PY));
    s.say(t(`기준을 넘어서 <b>밀어 맞춰요.</b> 구름이 한 겹이 돼요.`, `It clears the bar, so it <b>shifts to match</b>. The cloud becomes one layer.`));
  } else {
    s.say(
      t(
        `기준을 못 넘어서 안 밀어요. 천천히 움직이는 구름은 <b>두 겹</b>으로 남을 수 있어요.`,
        `It doesn't clear the bar, so it doesn't shift. A slow cloud can stay <b>doubled</b>.`,
      ),
    );
  }
}
export const stillCh: Chapter[] = [
  ["0%", s => stillNoise(s, 0)],
  [t("3% (기본)", "3% (default)"), s => stillNoise(s, 3)],
  [t("3%, 구름", "3%, cloud"), s => stillCloud(s, 3, 15, 40)],
  [t("10%, 느린 구름", "10%, slow cloud"), s => stillCloud(s, 10, 6, 20)],
];
