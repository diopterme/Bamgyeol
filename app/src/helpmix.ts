// 3 섞기·미리보기 ⓘ 그림 대본 ①: 섞기 방식·범위(막대) + 깜빡임(그래프·칸). 진짜 사진은 public/help(lab/make_help_pics.py).
import { HC, fadeIn, type Stage } from "./helppics";
import { KO, t } from "./i18n";
import type { Chapter } from "./helpstories";

const { RED, OK, AC, WARN, SUB } = HC,
  BAR = "#8fa3c9";
const Y0 = 290,
  SC = 2.4,
  ME = 2;

/** 진짜 사진 한 장(화면 가득 + 이름표). 설명은 아래 글에만(사진 안엔 글 없음) */
function photo(s: Stage, file: string, label: string, h: number) {
  const g = s.el("g", { opacity: 0 });
  s.el("rect", { width: 720, height: h, fill: "#0b0d12" }, g);
  s.el("image", { href: `/help/${file}.jpg`, width: 720, height: h, preserveAspectRatio: "xMidYMid slice" }, g);
  s.el("rect", { x: 10, y: 10, width: 11 + label.length * (KO ? 15 : 9), height: 32, rx: 7, fill: "#000c" }, g);
  s.txt(label, { x: 20, y: 32, "font-size": 16 }, g);
  return g;
}

type Bar = { r: Element; lv: Element; wt: Element; v: number; x: number; g: Element; lt: Element | null };
/** 같은 자리의 5장 값 막대. 가운데 = 이 장 */
function bars(s: Stage, vals: number[], lightAt: number, lightName = t("차 불빛", "Car light")): Bar[] {
  return vals.map((v, i) => {
    const x = 34 + i * 88,
      g = s.el("g"),
      me = i === ME;
    const r = s.el("rect", { x, y: Y0 - v * SC, width: 62, height: v * SC, rx: 4, fill: me ? AC : BAR }, g);
    s.txt(me ? t("이 장", "This frame") : t("옆 장", "Neighbor"), { x: x + 31, y: Y0 + 22, "text-anchor": "middle", fill: me ? AC : SUB, "font-size": 14 });
    const lv = s.txt(String(v), { x: x + 31, y: Y0 - v * SC - 8, "text-anchor": "middle" }, g);
    const wt = s.txt("", { x: x + 31, y: Y0 + 44, "text-anchor": "middle", "font-size": 14 });
    const lt = i === lightAt ? s.txt(lightName, { x: x + 31, y: Y0 - v * SC + 20, "text-anchor": "middle", fill: "#1b1400", "font-size": 12 }, g) : null;
    return { r, lv, wt, v, x, g, lt };
  });
}
function setBar(b: Bar, v: number) {
  const h = v * SC;
  b.r.setAttribute("height", String(h));
  b.r.setAttribute("y", String(Y0 - h));
  b.lv.setAttribute("y", String(Y0 - h - 8));
  b.lt?.setAttribute("y", String(Y0 - h + 20));
}
function mark(b: Bar, text: string, color: string) {
  b.wt.textContent = text;
  b.wt.setAttribute("fill", color);
}
/** 오른쪽 결과 막대가 차오름 */
async function result(s: Stage, value: number, color = OK) {
  s.el("line", { x1: 480, x2: 480, y1: 40, y2: Y0, stroke: "#30343c", "stroke-width": 2 });
  const r = s.el("rect", { x: 530, y: Y0, width: 110, height: 0, rx: 4, fill: color });
  await s.tween(700, t => {
    r.setAttribute("height", String(value * SC * t));
    r.setAttribute("y", String(Y0 - value * SC * t));
  });
  s.txt(String(Math.round(value)), { x: 585, y: Y0 - value * SC - 10, "text-anchor": "middle", "font-size": 18, fill: color });
  s.txt(t("결과", "Result"), { x: 585, y: Y0 + 22, "text-anchor": "middle", fill: color });
}
const SKY = [44, 37, 41, 43, 38],
  LIGHT = 92;
const withLight = (at: number) => SKY.map((v, i) => (i === at ? LIGHT : v));
const avg = (v: number[]) => v.reduce((a, b) => a + b, 0) / v.length;
/** 띠(band): 이 값 사이 */
function band(s: Stage, lo: number, hi: number, color: string, before: Element) {
  const e = s.el("rect", { x: 22, width: 450, y: Y0 - hi * SC, height: (hi - lo) * SC, fill: color, opacity: 0 });
  before.parentNode!.insertBefore(e, before);
  return e;
}

// ---------------- 섞기 방식 ----------------
const LEAD = t(
  `옆 장에 <span class="y">차 불빛</span>이 지나갔어요. 이 장에 끼어들면 안 돼요.`,
  `A <span class="y">car light</span> passed in a neighboring frame. It must not leak into this frame.`,
);

async function stackSimilar(s: Stage) {
  const vals = withLight(1),
    bs = bars(s, vals, 1);
  bs[1].r.setAttribute("fill", WARN);
  s.say(LEAD);
  await s.wait(1600);
  s.say(
    t(
      `<b>섬세하게</b>는 곳마다 이 장과 비교해서 <b>닮은 장만</b> 섞어요.`,
      `<b>Fine</b> compares every spot with this frame and blends in <b>only frames that look alike</b>.`,
    ),
  );
  mark(bs[ME], t("기준", "Base"), AC);
  for (const i of [0, 1, 3, 4]) {
    const same = Math.abs(vals[i] - vals[ME]) < 20;
    const ln = s.el("line", {
      x1: bs[ME].x + 31,
      y1: Y0 - vals[ME] * SC,
      x2: bs[i].x + 31,
      y2: Y0 - vals[i] * SC,
      stroke: same ? OK : RED,
      "stroke-width": 2.5,
      "stroke-dasharray": "5 4",
    });
    await s.wait(420);
    mark(bs[i], same ? t("섞음", "Used") : t("뺌", "Left out"), same ? OK : RED);
    if (!same) await s.tween(350, t => bs[i].g.setAttribute("opacity", String(1 - 0.75 * t)));
    ln.remove();
  }
  await result(s, avg(vals.filter((_, i) => i !== 1)));
  await s.wait(1000);
  s.say(t(`진짜 사진에서는 <b>불빛이 그대로 남고 번지지 않아요.</b>`, `In a real photo, <b>lights stay as they are and don't smear</b>.`));
  await fadeIn(s, photo(s, "stack_similar", t("섬세하게", "Fine"), 340), 500);
}

async function stackReject(s: Stage) {
  const vals = withLight(1),
    bs = bars(s, vals, 1);
  bs[1].r.setAttribute("fill", WARN);
  s.say(LEAD);
  await s.wait(1600);
  const hi = 56,
    b = band(s, 28, hi, WARN, bs[0].g);
  s.say(
    t(
      `<b>강하게</b>는 <span class="y">노란 띠</span> 밖으로 튄 값을 띠 끝까지 깎은 뒤 모두 섞어요.`,
      `<b>Strong</b> trims values that jump outside the <span class="y">yellow band</span> down to its edge, then blends them all.`,
    ),
  );
  await s.tween(500, t => b.setAttribute("opacity", String(0.22 * t)));
  await s.wait(500);
  await s.tween(800, t => setBar(bs[1], LIGHT + (hi - LIGHT) * t));
  bs[1].lv.textContent = String(hi);
  bs.forEach((x, i) => mark(x, i === 1 ? t("깎음", "Trimmed") : t("섞음", "Used"), i === 1 ? WARN : OK));
  await result(s, avg(vals.map(v => Math.min(v, hi))));
  await s.wait(1000);
  s.say(
    t(
      `진짜 사진에서는 많이 섞은 만큼 노이즈가 잘 줄어요. 대신 <b>불빛이 흐려지고 다른 장 불빛이 번져요.</b>`,
      `In a real photo, blending more frames removes more noise. But <b>lights get dimmer and lights from other frames smear in</b>.`,
    ),
  );
  await fadeIn(s, photo(s, "stack_reject", t("강하게", "Strong"), 340), 500);
}

async function stackMean(s: Stage) {
  const vals = withLight(1),
    bs = bars(s, vals, 1);
  bs[1].r.setAttribute("fill", WARN);
  s.say(LEAD);
  await s.wait(1600);
  s.say(
    t(
      `<b>평균</b>은 따지지 않고 5장을 <b>똑같이</b> 섞어요. 가장 빨라요.`,
      `<b>Average</b> blends all 5 frames <b>equally</b>, no questions asked. It's the fastest.`,
    ),
  );
  bs.forEach(x => mark(x, t("섞음", "Used"), OK));
  await s.wait(800);
  await result(s, avg(vals), RED);
  await s.wait(1000);
  s.say(
    t(
      `진짜 사진에서는 <b>불빛이 흐려지고 다른 장 불빛이 번져 들어와요.</b>`,
      `In a real photo, <b>lights get dimmer and lights from other frames smear in</b>.`,
    ),
  );
  await fadeIn(s, photo(s, "stack_mean", t("평균", "Average"), 340), 500);
}
async function stackEcho(s: Stage) {
  const vals = withLight(1),
    bs = bars(s, vals, 1);
  bs[1].r.setAttribute("fill", WARN);
  s.say(t(`옆 장에 <span class="y">차 불빛</span>이 지나갔어요.`, `A <span class="y">car light</span> passed in a neighboring frame.`));
  await s.wait(1600);
  s.say(
    t(
      `<b>잔상</b>은 지금 장 위에 <b>지나간 장의 불빛</b>만 옅게 얹어요. 앞으로 올 장은 안 봐요.`,
      `<b>Echo</b> lays faint <b>lights from past frames</b> over the current frame. It ignores frames still to come.`,
    ),
  );
  const w = [0.36, 0.6, 1, 0, 0]; // 2장 전·1장 전·이 장·뒤 장들(잔상 길이 0.6)
  for (let i = 0; i < bs.length; ++i) {
    mark(bs[i], i === ME ? t("그대로", "As is") : Math.round(w[i] * 100) + "%", w[i] ? OK : RED);
    if (!w[i]) await s.tween(300, t => bs[i].g.setAttribute("opacity", String(1 - 0.75 * t)));
    else await s.wait(300);
  }
  const bg = [...vals].sort((a, b) => a - b)[2];
  await result(s, bg + w[1] * (vals[1] - bg), WARN);
  await s.wait(1000);
  s.say(
    t(
      `1장 전 불빛이 <b>60% 밝기로 남아요.</b> 이 장 불빛은 그대로예요. 노이즈도 지우려면 <b>섬세 모드</b>를 켜요.`,
      `The light from 1 frame ago <b>stays at 60% brightness</b>. This frame's light is unchanged. To remove noise too, turn on <b>Fine mode</b>.`,
    ),
  );
}
/** 진짜 차 불빛 장면: 방식 단추로 바꿔 보며 한 장씩 재생. 그림 = car_<방식>.jpg(580×290 장 12개 가로로) */
const CAR_FRAMES = 12,
  CAR_W = 580,
  CAR_H = 290;
const CAR_WAYS: [string, string][] = [
  ["similar", t("섬세하게", "Fine")],
  ["reject", t("강하게", "Strong")],
  ["mean", t("평균", "Average")],
  ["echo", t("잔상", "Echo")],
];
async function stackCars(s: Stage) {
  s.say(
    t(
      `진짜 차 불빛 장면이에요. 아래 이름을 눌러 바꿔 보세요. <b>잔상</b>은 지금 불빛은 그대로, 지나간 불빛이 옅은 꼬리로 남아요.`,
      `This is a real scene with car lights. Click a name below to switch. With <b>Echo</b>, the current light stays as is and past lights leave a faint tail.`,
    ),
  );
  s.el("rect", { width: 720, height: CAR_H, fill: "#0b0d12" });
  const view = s.el("svg", { x: (720 - CAR_W) / 2, width: CAR_W, height: CAR_H, viewBox: `0 0 ${CAR_W} ${CAR_H}` });
  const im = s.el("image", { width: CAR_W * CAR_FRAMES, height: CAR_H }, view);
  const btns = CAR_WAYS.map(([file, name], i) => {
    const g = s.el("g", { cursor: "pointer" }),
      x = 8 + i * 178;
    const r = s.el("rect", { x, y: CAR_H + 10, width: 170, height: 36, rx: 8 }, g);
    const t = s.txt(name, { x: x + 85, y: CAR_H + 33, "text-anchor": "middle" }, g);
    g.addEventListener("click", () => pick(i));
    return { file, r, t };
  });
  const pick = (k: number) => {
    im.setAttribute("href", `/help/car_${btns[k].file}.jpg`);
    btns.forEach((b, i) => {
      b.r.setAttribute("fill", i === k ? AC : "#262b36");
      b.t.setAttribute("fill", i === k ? "#0b0d12" : "#e2e8f5");
    });
  };
  pick(3);
  if (s.reduce) return; // 움직임 줄이기: 한 장만
  for (let f = 0; ; f = (f + 1) % CAR_FRAMES) {
    view.setAttribute("viewBox", `${f * CAR_W} 0 ${CAR_W} ${CAR_H}`);
    await s.wait(260);
  }
}
export const stackCh: Chapter[] = [
  [t("섬세하게", "Fine"), stackSimilar],
  [t("강하게", "Strong"), stackReject],
  [t("평균", "Average"), stackMean],
  [t("잔상", "Echo"), stackEcho],
  [t("차 불빛 비교", "Compare car lights"), stackCars],
];

// ---------------- '같다'고 볼 범위 ----------------
async function range(s: Stage, half: number, lines: [string, string], shot: [string, string]) {
  const vals = [58, 37, 41, 46, 26],
    bs = bars(s, vals, -1),
    lo = 41 - half,
    hi = 41 + half;
  s.say(
    t(
      `이 장과 값이 <span class="g">초록 띠</span> 안에 있으면 "같다"고 보고 섞어요.`,
      `If a value falls inside the <span class="g">green band</span> around this frame, it counts as "the same" and is blended.`,
    ),
  );
  const b = band(s, lo, hi, OK, bs[0].g);
  await s.tween(600, t => b.setAttribute("opacity", String(0.2 * t)));
  await s.wait(700);
  const used = vals.filter(v => v >= lo && v <= hi);
  for (let i = 0; i < 5; i++) {
    const inside = vals[i] >= lo && vals[i] <= hi;
    mark(bs[i], i === ME ? t("기준", "Base") : inside ? t("섞음", "Used") : t("뺌", "Left out"), i === ME ? AC : inside ? OK : RED);
    if (!inside) await s.tween(300, t => bs[i].g.setAttribute("opacity", String(1 - 0.75 * t)));
    await s.wait(200);
  }
  await result(s, avg(used));
  s.say(t(`섞은 장은 <b>${used.length}장</b>이에요. ${lines[0]}`, `<b>${used.length} frames</b> were blended. ${lines[0]}`));
  await s.wait(1600);
  s.say(lines[1]);
  await fadeIn(s, photo(s, ...shot, 340), 500);
}
export const rangeCh: Chapter[] = [
  [
    t("좁게", "Narrow"),
    s =>
      range(
        s,
        7,
        [
          t(`띠가 좁아서 적게 섞여요.`, `The band is narrow, so fewer frames are blended.`),
          t(
            `진짜 사진에서는 <b>노이즈와 색 얼룩이 남아요.</b> 대신 잔상이 안 남아요.`,
            `In a real photo, <b>noise and color blotches remain</b>. But no ghosting is left.`,
          ),
        ],
        ["str_05", t("좁게 (0.5)", "Narrow (0.5)")],
      ),
  ],
  [
    t("넓게", "Wide"),
    s =>
      range(
        s,
        22,
        [
          t(`띠가 넓어서 많이 섞여요.`, `The band is wide, so more frames are blended.`),
          t(
            `진짜 사진에서는 <b>노이즈가 더 줄어 매끈해요.</b> 대신 구름과 불빛 잔상이 남을 수 있어요.`,
            `In a real photo, <b>there is less noise and it looks smoother</b>. But clouds and lights can leave ghosting.`,
          ),
        ],
        ["str_6", t("넓게 (6)", "Wide (6)")],
      ),
  ],
];

// ---------------- 튀는 값 깎는 기준 ----------------
async function rejectK(s: Stage, half: number, label: string, end: string) {
  const vals = withLight(3),
    bs = bars(s, vals, 3),
    hi = 41 + half;
  bs[3].r.setAttribute("fill", WARN);
  const b = band(s, 41 - half, hi, WARN, bs[0].g);
  s.say(
    t(
      `<span class="y">노란 띠</span>는 보통 노이즈 크기의 <b>${label}</b>예요. 밖으로 튄 값은 띠 끝까지 깎아요.`,
      `The <span class="y">yellow band</span> is <b>${label}</b> the usual noise level. Values that jump outside are trimmed to its edge.`,
    ),
  );
  await s.tween(600, t => b.setAttribute("opacity", String(0.22 * t)));
  await s.wait(800);
  const used = vals.map(v => Math.min(hi, Math.max(41 - half, v)));
  await s.tween(800, t => bs.forEach((x, i) => setBar(x, vals[i] + (used[i] - vals[i]) * t)));
  bs.forEach((x, i) => {
    x.lv.textContent = String(Math.round(used[i]));
    mark(x, used[i] !== vals[i] ? t("깎음", "Trimmed") : t("그대로", "As is"), used[i] !== vals[i] ? WARN : OK);
  });
  await result(s, avg(used));
  s.say(end);
}
export const rejectCh: Chapter[] = [
  [
    t("작게", "Low"),
    s =>
      rejectK(
        s,
        8,
        t("1.5배", "1.5x"),
        t(
          `불빛이 많이 깎여서 <b>잔상이 줄어요.</b> 보통 값도 깎여서 <b>노이즈는 덜 줄어요.</b>`,
          `Lights get trimmed a lot, so <b>there is less ghosting</b>. Normal values get trimmed too, so <b>less noise is removed</b>.`,
        ),
      ),
  ],
  [
    t("크게", "High"),
    s =>
      rejectK(
        s,
        32,
        t("6배", "6x"),
        t(`거의 안 깎여서 <b>평균</b>과 비슷해져요. 그래서 불빛이 번져요.`, `Almost nothing gets trimmed, so it works like <b>Average</b>. Lights smear.`),
      ),
  ],
];

// ---------------- 불빛 잔상 끊기 ----------------
async function ghost(s: Stage, on: boolean) {
  const vals = [44, 37, 41, 43, 74],
    bs = bars(s, vals, 4);
  bs[4].r.setAttribute("fill", WARN);
  const b = band(s, 29, 53, OK, bs[0].g);
  s.say(
    t(
      `옆 장 한 장에만 차 불빛이 지나갔어요. 범위 밖의 값도 <b>조금은</b> 섞여서 잔상이 남아요.`,
      `A car light passed in just one neighboring frame. Values outside the range still blend in <b>a little</b>, so ghosting is left.`,
    ),
  );
  await s.tween(500, t => b.setAttribute("opacity", String(0.2 * t)));
  await s.wait(1400);
  [0, 3].forEach(i => mark(bs[i], t("섞음", "Used"), OK));
  mark(bs[1], t("섞음", "Used"), OK);
  mark(bs[ME], t("기준", "Base"), AC);
  if (!on) {
    mark(bs[4], t("조금 섞임", "A little"), WARN);
    await s.tween(400, t => bs[4].g.setAttribute("opacity", String(1 - 0.5 * t)));
    await result(s, avg(vals.slice(0, 4)) + 3, WARN);
    s.say(t(`끄면 불빛이 <b>희미하게 번져 남아요.</b> 기본은 꺼 둬요.`, `When off, the light <b>leaves a faint smear</b>. It's off by default.`));
    return;
  }
  const cut = s.el("line", { x1: 22, x2: 472, y1: Y0 - 65 * SC, y2: Y0 - 65 * SC, stroke: RED, "stroke-width": 2.5, "stroke-dasharray": "8 5", opacity: 0 });
  s.txt(t("이 선을 넘으면 안 섞어요", "Above this line: not blended"), { x: 28, y: Y0 - 65 * SC - 8, fill: RED, "font-size": 13 });
  await fadeIn(s, cut, 400);
  await s.wait(500);
  mark(bs[4], t("안 섞음", "Not used"), RED);
  await s.tween(400, t => bs[4].g.setAttribute("opacity", String(1 - 0.8 * t)));
  await result(s, avg(vals.slice(0, 4)));
  s.say(
    t(
      `켜면 불빛을 <b>아예 안 섞어서</b> 잔상이 안 남아요. 대신 불빛 가장자리에 <b>색 얼룩</b>이 생길 수 있어요.`,
      `When on, the light is <b>not blended at all</b>, so no ghosting is left. But <b>color blotches</b> can appear at the edges of lights.`,
    ),
  );
}
export const ghostCh: Chapter[] = [
  [t("끔", "Off"), s => ghost(s, false)],
  [t("켬", "On"), s => ghost(s, true)],
];

// ---------------- 깜빡임 공통: 줄 그래프 ----------------
const GX0 = 56,
  GX1 = 690,
  GY0 = 290,
  GY1 = 40;
type G = { line: Element; set: (vs: number[]) => void };
function axes(s: Stage, xName: string) {
  s.el("line", { x1: GX0, x2: GX1, y1: GY0, y2: GY0, stroke: "#ffffff30" });
  s.el("line", { x1: GX0, x2: GX0, y1: GY1, y2: GY0, stroke: "#ffffff30" });
  s.txt(t("밝기", "Brightness"), { x: 12, y: GY1 + 12, fill: SUB, "font-size": 14 });
  s.txt(xName, { x: GX1, y: GY0 + 22, "text-anchor": "end", fill: SUB, "font-size": 14 });
}
function plot(s: Stage, color: string, width = 2.5): G {
  const line = s.el("polyline", { fill: "none", stroke: color, "stroke-width": width, "stroke-linejoin": "round" });
  const set = (vs: number[]) =>
    line.setAttribute("points", vs.map((v, i) => `${GX0 + (i * (GX1 - GX0)) / (vs.length - 1)},${GY0 - v * (GY0 - GY1)}`).join(" "));
  return { line, set };
}
const lerp = (a: number[], b: number[], t: number) => a.map((v, i) => v + (b[i] - v) * t);
/** 앞뒤 w장 평균 */
const smooth = (v: number[], w: number) =>
  v.map((_, i) => {
    const h = (w - 1) / 2,
      part = v.slice(Math.max(0, i - h), i + h + 1);
    return avg(part);
  });
const wobbleOf = (n: number, seed: number, amp: number) => {
  let r = seed;
  return Array.from({ length: n }, () => ((r = (r * 16807) % 2147483647) / 2147483647 - 0.5) * amp);
};
function legend(s: Stage, color: string, text: string, y = 28) {
  s.txt(text, { x: GX1, y, "text-anchor": "end", fill: color, "font-size": 14 });
}

// ---------------- 평균 낼 앞뒤 장 수 ----------------
const STEP_AT = 40,
  N = 80;
const WOB = wobbleOf(N, 17, 0.14);
const SCENE = WOB.map((d, i) => (i < STEP_AT ? 0.38 : 0.68) + d);
async function flkWindow(s: Stage, w: number, end: string) {
  axes(s, t("장 →", "Frames →"));
  const a = plot(s, SUB, 1.8),
    b = plot(s, AC, 3);
  a.set(SCENE);
  b.set(SCENE);
  legend(s, SUB, t("회색은 원본, 파랑은 고른 뒤", "Gray: original. Blue: evened out"));
  const moon = s.txt(t("달이 떠서 진짜로 밝아져요", "The moon rises: a real change"), {
    x: GX0 + ((GX1 - GX0) * STEP_AT) / N - 10,
    y: 260,
    "text-anchor": "end",
    fill: WARN,
    "font-size": 13,
  });
  moon.setAttribute("opacity", "0");
  s.say(t(`들쭉날쭉한 밝기를 <b>앞뒤 ${w}장 평균</b>에 맞춰요.`, `It matches jagged brightness to the <b>average of the ${w} frames around it</b>.`));
  await s.wait(1300);
  await s.tween(1600, t => b.set(lerp(SCENE, smooth(SCENE, w), t)));
  await fadeIn(s, moon, 400);
  s.say(end);
}
export const flkWindowCh: Chapter[] = [
  [
    t("적게 (5장)", "Few (5 frames)"),
    s =>
      flkWindow(
        s,
        5,
        t(`진짜 변화를 <b>바로 따라가요.</b> 대신 <b>출렁임이 조금 남아요.</b>`, `It <b>follows real changes right away</b>. But <b>some wobble remains</b>.`),
      ),
  ],
  [
    t("많이 (31장)", "Many (31 frames)"),
    s =>
      flkWindow(
        s,
        31,
        t(
          `<b>밝기가 매끈하게 이어져요.</b> 대신 진짜 변화를 <b>늦게 따라가요.</b>`,
          `<b>Brightness flows smoothly</b>. But it <b>follows real changes late</b>.`,
        ),
      ),
  ],
];

// ---------------- 튄 한 장 막기 ----------------
const FLAT = wobbleOf(N, 29, 0.04).map(d => 0.45 + d);
const SPIKE = FLAT.map((v, i) => (i === 40 ? 0.95 : v));
const clip = (v: number[], lim: number) => v.map(x => Math.min(0.45 + lim, x));
async function flkLimit(s: Stage, on: boolean) {
  axes(s, t("장 →", "Frames →"));
  const a = plot(s, SUB, 1.8),
    b = plot(s, AC, 3);
  a.set(SPIKE);
  b.set(SPIKE);
  legend(s, SUB, t("회색은 원본, 파랑은 고른 뒤", "Gray: original. Blue: evened out"));
  s.txt(t("차 불빛이 스친 한 장", "One frame hit by a car light"), {
    x: GX0 + ((GX1 - GX0) * 40) / N + 12,
    y: GY0 - 0.95 * 250 + 8,
    fill: WARN,
    "font-size": 13,
  });
  s.say(t(`차 불빛 때문에 <span class="y">한 장만</span> 확 밝아요.`, `A car light makes <span class="y">just one frame</span> much brighter.`));
  await s.wait(1500);
  const to = smooth(on ? clip(SPIKE, 0.1) : SPIKE, 15);
  await s.tween(1500, t => b.set(lerp(SPIKE, to, t)));
  s.say(
    on
      ? t(
          `켜면 튄 한 장의 밝기를 깎은 뒤 평균을 내요. 그래서 <b>앞뒤 장이 안 출렁여요.</b>`,
          `When on, it trims that one frame's brightness before averaging. So <b>nearby frames don't wobble</b>.`,
        )
      : t(`끄면 그 한 장 때문에 <b>앞뒤 15장이 같이 밝아져요.</b>`, `When off, that one frame makes <b>the 15 frames around it brighter too</b>.`),
  );
}
export const flkLimitCh: Chapter[] = [
  [t("끔", "Off"), s => flkLimit(s, false)],
  [t("켬", "On"), s => flkLimit(s, true)],
];

// ---------------- 깜빡임 한 번 더 ----------------
async function flkAgain(s: Stage) {
  axes(s, t("장 →", "Frames →"));
  const start = wobbleOf(N, 41, 0.34).map(d => 0.5 + d),
    once = start.map(v => 0.5 + (v - 0.5) * 0.28),
    twice = start.map(v => 0.5 + (v - 0.5) * 0.08);
  const a = plot(s, SUB, 1.8),
    b = plot(s, AC, 3);
  a.set(start);
  b.set(start);
  const lab = s.txt("", { x: GX1, y: 28, "text-anchor": "end", fill: AC, "font-size": 14 });
  s.say(t(`먼저 원본 밝기를 재서 한 번 고르게 맞춰요.`, `First it measures the source brightness and evens it out once.`));
  await s.wait(900);
  await s.tween(1300, t => b.set(lerp(start, once, t)));
  lab.textContent = t("1번 고른 뒤", "After 1st pass");
  s.say(
    t(`노이즈를 지운 <b>완성본</b>에는 <b>작은 출렁임</b>이 남아 있을 수 있어요.`, `The denoised <b>final output</b> can still have <b>small wobbles</b>.`),
  );
  await s.wait(1800);
  await s.tween(1300, t => b.set(lerp(once, twice, t)));
  lab.textContent = t("한 번 더 고른 뒤", "After 2nd pass");
  s.say(
    t(
      `완성본 전체를 다시 재서 한 번 더 고쳐요. <b>땅 깜빡임이 더 줄어요.</b>`,
      `It measures the whole final output again and fixes it once more. <b>Ground flicker drops further</b>.`,
    ),
  );
}
export const flkAgainCh: Chapter[] = [[t("한 번 더 잡기", "Second pass"), flkAgain]];

// ---------------- 칸 깜빡임(진짜 풍경 + 칸 어둡게) ----------------
const FRAME_H = 405;
function frameBase(s: Stage) {
  s.el("image", { href: "/help/frame.jpg", width: 720, height: FRAME_H });
}
function gridOn(s: Stage, cols: number, rows: number, color = "#ffffff55") {
  const g = s.el("g", { stroke: color, "stroke-width": 1, fill: "none" });
  for (let i = 1; i < cols; i++) s.el("line", { x1: (i * 720) / cols, x2: (i * 720) / cols, y1: 0, y2: FRAME_H }, g);
  for (let i = 1; i < rows; i++) s.el("line", { x1: 0, x2: 720, y1: (i * FRAME_H) / rows, y2: (i * FRAME_H) / rows }, g);
  return g;
}
function dimCells(s: Stage, cols: number, rows: number) {
  const out: Element[] = [];
  for (let y = 0; y < rows; y++)
    for (let x = 0; x < cols; x++)
      out.push(s.el("rect", { x: (x * 720) / cols, y: (y * FRAME_H) / rows, width: 720 / cols, height: FRAME_H / rows, fill: "#000", opacity: 0 }));
  return out;
}
async function flicker(s: Stage, cells: Element[], ticks: number, amp: number, seed: number) {
  let r = seed;
  for (let k = 0; k < ticks; k++) {
    for (const c of cells) c.setAttribute("opacity", String(((r = (r * 16807) % 2147483647) / 2147483647) * amp));
    await s.wait(130);
  }
}
const calm = (s: Stage, cells: Element[], ms: number) => {
  const from = cells.map(c => Number(c.getAttribute("opacity")));
  return s.tween(ms, t => cells.forEach((c, i) => c.setAttribute("opacity", String(from[i] * (1 - t)))));
};

async function flkWhole(s: Stage) {
  frameBase(s);
  const all = s.el("rect", { width: 720, height: FRAME_H, fill: "#000", opacity: 0 });
  s.say(t(`<b>화면 전체</b>가 장마다 밝았다 어두웠다 해요.`, `The <b>whole picture</b> gets brighter and darker from frame to frame.`));
  await flicker(s, [all], 22, 0.5, 13);
  s.say(t(`전체 밝기를 <b>고르게</b> 맞춰요.`, `It <b>evens out</b> the overall brightness.`));
  await calm(s, [all], 900);
  s.say(t(`<b>깜빡임이 멈췄어요.</b>`, `<b>The flicker has stopped.</b>`));
}
async function flkPart(s: Stage) {
  frameBase(s);
  gridOn(s, 10, 6);
  const cells = dimCells(s, 10, 6);
  s.say(t(`화면 전체가 아니라 <b>곳곳이 따로</b> 깜빡이기도 해요.`, `Sometimes it's not the whole picture: <b>different areas</b> flicker on their own.`));
  await flicker(s, cells, 22, 0.4, 7);
  s.say(t(`칸으로 나눠 <b>칸마다 따로</b> 맞춰요.`, `It splits the picture into cells and evens out <b>each cell on its own</b>.`));
  await calm(s, cells, 900);
  s.say(t(`<b>곳곳의 깜빡임도 멈췄어요.</b>`, `<b>The local flicker has stopped too.</b>`));
}
export const flkWholeCh: Chapter[] = [[t("화면 전체 깜빡임", "Global flicker"), flkWhole]];
export const flkPartCh: Chapter[] = [[t("부분 깜빡임", "Local flicker"), flkPart]];

// ---------------- 부분 깜빡임 칸 수 ----------------
async function flkCells(s: Stage, cols: number, end: string) {
  frameBase(s);
  const rows = Math.max(1, Math.round((cols * 405) / 720));
  gridOn(s, cols, rows);
  const cx = Math.floor(cols * 0.72),
    cy = Math.floor(rows * 0.84);
  const cell = s.el("rect", { x: (cx * 720) / cols, y: (cy * FRAME_H) / rows, width: 720 / cols, height: FRAME_H / rows, fill: WARN, opacity: 0 });
  s.say(
    t(
      `가로 <b>${cols}칸</b>으로 나눠요. 세로 칸 수는 화면 비율에 맞춰 정해요.`,
      `It splits the width into <b>${cols} cells</b>. The number of rows follows the picture's shape.`,
    ),
  );
  await s.wait(1000);
  for (let k = 0; k < 12; k++) {
    cell.setAttribute("opacity", k % 2 ? "0.45" : "0.08");
    await s.wait(170);
  }
  s.say(end);
}
export const flkCellsCh: Chapter[] = [
  [
    t("적게 (4칸)", "Few (4 cells)"),
    s =>
      flkCells(
        s,
        4,
        t(
          `<span class="y">한 칸이 넓어요.</span> 좁은 곳만 깜빡여도 넓게 같이 고쳐요.`,
          `<span class="y">Each cell is big.</span> Even if only a small area flickers, a wide area gets corrected with it.`,
        ),
      ),
  ],
  [
    t("많이 (24칸)", "Many (24 cells)"),
    s => flkCells(s, 24, t(`<b>좁은 곳만 따로</b> 고쳐요. 기본은 30칸이에요.`, `It fixes <b>small areas on their own</b>. The default is 30 cells.`)),
  ],
];

// ---------------- 진짜 변화로 볼 기준 ----------------
const LAMP_AT = 40;
async function realChange(s: Stage, on: boolean) {
  axes(s, t("장 →", "Frames →"));
  const start = wobbleOf(N, 53, 0.05).map((d, i) => (i < LAMP_AT ? 0.25 : 0.72) + d);
  const a = plot(s, SUB, 1.8),
    b = plot(s, AC, 3);
  a.set(start);
  b.set(start);
  legend(s, SUB, t("회색은 원본 칸, 파랑은 고른 뒤", "Gray: original cell. Blue: evened out"));
  s.txt(t("가로등이 켜져요", "A streetlight turns on"), { x: GX0 + ((GX1 - GX0) * LAMP_AT) / N + 10, y: 66, fill: WARN, "font-size": 13 });
  s.say(
    t(
      `어느 칸에서 <span class="y">가로등이 켜졌어요.</span> 깜빡임이 아니라 진짜 변화예요.`,
      `In one cell, <span class="y">a streetlight turned on</span>. That's a real change, not flicker.`,
    ),
  );
  await s.wait(1600);
  const to = on ? start.map((v, i) => (i < LAMP_AT ? 0.25 : 0.72) + (v - (i < LAMP_AT ? 0.25 : 0.72)) * 0.3) : smooth(start, 31);
  await s.tween(1500, t => b.set(lerp(start, to, t)));
  s.say(
    on
      ? t(
          `켜면 기준보다 크게 바뀐 칸은 <b>안 고쳐요. 그래서 가로등이 그대로 켜져요.</b>`,
          `When on, cells that change more than the threshold <b>are left alone, so the streetlight turns on as it really did</b>.`,
        )
      : t(
          `끄면 이 변화도 깜빡임으로 보고 고쳐요. 그래서 <b>가로등이 서서히 켜지는 것처럼 보여요.</b>`,
          `When off, this change is treated as flicker and corrected. So <b>the streetlight seems to fade in slowly</b>.`,
        ),
  );
}
export const realChangeCh: Chapter[] = [
  [t("끔", "Off"), s => realChange(s, false)],
  [t("켬", "On"), s => realChange(s, true)],
];
