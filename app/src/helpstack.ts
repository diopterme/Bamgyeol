// 겹치기·섞기 방식 ⓘ 대본: 왜 겹치나 · 섬세하게 · 강하게 · 평균 · 잔상 · 차 불빛 비교.
// 진짜 연속 7장으로 한 장씩 섞이는 과정을 보여 줌. 마지막 그림은 앱이 만든 결과(lab/make_story_pics.py).
import { HC, fadeIn, type Stage } from "./helppics";
import { Layers, ME, N, PIC_H, badge, lens, lensAt, pic, preload, setOp, seven, stageBox, strip } from "./helpscene";
import type { Chapter } from "./helpstories";
import { t } from "./i18n";
import { FLY, NOISE, PLANES } from "./storydata";

const { RED, OK, AC, WARN, SUB } = HC;
const full = { width: 720, height: PIC_H };

// ---------------- 왜 겹치나 ----------------
const BASE = 330,
  UP = 2.5; // 막대 바닥·노이즈 1 당 px
function noiseBar(s: Stage, x: number, w: number, v: number, name: string, color: string) {
  const r = s.el("rect", { x, width: w, y: BASE, height: 0, rx: 3, fill: color });
  const n = s.txt("", { x: x + w / 2, y: BASE - 8, "text-anchor": "middle", fill: color, "font-size": 15 });
  s.txt(name, { x: x + w / 2, y: BASE + 20, "text-anchor": "middle", fill: SUB, "font-size": 13 });
  return async (ms: number) => {
    await s.tween(ms, k => {
      r.setAttribute("height", String(v * UP * k));
      r.setAttribute("y", String(BASE - v * UP * k));
      n.setAttribute("y", String(BASE - v * UP * k - 8));
    });
    n.textContent = String(v);
  };
}
async function stackWhy(s: Stage) {
  const means = Array.from({ length: N - 1 }, (_, i) => `why_n${i + 2}`);
  await preload(s, [...seven("why"), ...means, "why_fine"]);
  const at = { width: PIC_H, height: PIC_H };
  const one = new Layers(s, s.svg, seven("why"), at),
    run = new Layers(s, s.svg, ["why_0", ...means, "why_fine"], at),
    say = badge(s, s.svg);
  s.txt(t("노이즈 크기 (한 장 = 100)", "Noise (1 frame = 100)"), { x: 428, y: 34, fill: SUB, "font-size": 14 });
  s.el("line", { x1: 424, x2: 712, y1: BASE, y2: BASE, stroke: "#3a4152", "stroke-width": 2 });
  const bars = NOISE.n.map((v, i) => noiseBar(s, 428 + i * 32, 26, v, String(i + 1), i ? AC : RED));
  const last = noiseBar(s, 668, 40, NOISE.fine, t("완성", "Final"), OK);
  s.txt(t("겹친 장 수", "Frames stacked"), { x: 538, y: BASE + 44, "text-anchor": "middle", fill: SUB, "font-size": 13 });

  s.say(
    t(
      `밤하늘 한 곳을 키운 그림이에요. 7장을 넘겨 보면 별은 제자리인데 <span class="r">자글자글한 점은 계속 바뀌어요.</span> 이 점이 노이즈예요.`,
      `This is a small part of the night sky, enlarged. Over 7 frames the stars stay in place and <span class="r">the grain keeps changing</span>. That grain is noise.`,
    ),
  );
  void bars[0](800).catch(() => {});
  for (let k = 0; k < 3 * N; k++) {
    one.only(k % N);
    say(t(`${(k % N) + 1}번째 장`, `Frame ${(k % N) + 1}`));
    await s.wait(200);
  }
  s.say(
    t(
      `여러 장을 평균 내면 별은 남고 <span class="g">노이즈는 흐려져요.</span>`,
      `Averaging the frames keeps the stars and <span class="g">fades the noise</span>.`,
    ),
  );
  for (let n = 1; n <= N; n++) {
    run.only(n - 1);
    say(t(`${n}장 겹침`, `${n} stacked`), n > 1 ? AC : "#fff");
    if (n > 1) await bars[n - 1](450);
    await s.wait(450);
  }
  await s.wait(900);
  s.say(
    t(
      `겹치고 남은 노이즈는 한 번 더 다듬어요. 이 장면에서는 노이즈가 100에서 <span class="g">${NOISE.fine}</span>까지 줄었어요.`,
      `Bamgyeol then smooths the noise that is left. In this scene it went from 100 to <span class="g">${NOISE.fine}</span>.`,
    ),
  );
  setOp(run.imgs[N - 1], 1);
  await Promise.all([fadeIn(s, run.imgs[N], 900), last(900)]);
  say(t("밤결 결과", "Bamgyeol result"), OK);
}
async function stackCount(s: Stage) {
  const items: [string, string][] = [
    [t("3장", "3 frames"), "win_3"],
    [t("7장 (기본)", "7 frames (default)"), "win_7"],
    [t("15장", "15 frames"), "win_15"],
  ];
  items.forEach(([name, file], i) => {
    s.el("image", { href: `/help/${file}.jpg`, x: i * 242, y: 60, width: 236, height: 236 });
    s.txt(name, { x: i * 242 + 118, y: 326, "text-anchor": "middle", "font-size": 17 });
  });
  s.say(
    t(
      `많이 겹칠수록 노이즈가 줄지만 줄어드는 폭은 점점 작아져요. 15장은 7장보다 약 1.9배 오래 걸려요.`,
      `More frames mean less noise, but each extra frame helps less. 15 frames take about 1.9x as long as 7.`,
    ),
  );
}
export const whyCh: Chapter[] = [
  [t("왜 여러 장을 겹치나", "Why stack frames"), stackWhy],
  [t("3장·7장·15장", "3, 7, 15 frames"), stackCount],
];

// ---------------- 섞기 방식: 비행기가 지나가는 7장 ----------------
const LENS = { x: 630, y: 296, r: 76 },
  SPOT = [130, 274],
  FLY_AT = { x: 262, y: 88, r: 66 };
/** 7장 줄 + 큰 그림 + 확대경 둘(하늘·비행기 자리). done = 이 방식으로 앱이 만든 그림 */
async function mixScene(s: Stage, done: "fine" | "strong" | "mean") {
  await preload(s, [...seven("mix"), `mix_${done}`, ...seven("why"), "why_fine", ...seven("fly"), `fly_${done}`]);
  const row = strip(s, seven("mix")),
    big = stageBox(s);
  const all = new Layers(s, big, seven("mix"), full),
    end = s.el("image", { href: pic(`mix_${done}`), ...full, opacity: 0 }, big);
  const marks = s.el("g", {}, big);
  const l = lens(s, big, "hk-l", SPOT, LENS.x, LENS.y, LENS.r, t("하늘 확대", "Sky, zoomed"));
  const at = lensAt(LENS.x, LENS.y, LENS.r);
  const zoom = new Layers(s, l.pics, seven("why"), at),
    zoomEnd = s.el("image", { href: pic("why_fine"), ...at, opacity: 0 }, l.pics);
  const f = lens(s, big, "hk-f", FLY, FLY_AT.x, FLY_AT.y, FLY_AT.r, t("비행기 자리 확대", "Plane's spot, zoomed"));
  const fat = lensAt(FLY_AT.x, FLY_AT.y, FLY_AT.r);
  const fly = new Layers(s, f.pics, seven("fly"), fat),
    flyEnd = s.el("image", { href: pic(`fly_${done}`), ...fat, opacity: 0 }, f.pics);
  const say = badge(s, big);
  return { row, marks, say, srcs: [all, zoom, fly], ends: [end, zoomEnd, flyEnd] };
}
type Mix = Awaited<ReturnType<typeof mixScene>>;
async function lead(s: Stage, m: Mix) {
  s.say(
    t(
      `별을 맞춰 놓은 7장이에요. <span class="y">비행기</span>가 지나가고 있어서 장마다 자리가 달라요.`,
      `The stars in these 7 frames are already aligned. <span class="y">A plane</span> is passing, so it is in a different place in each one.`,
    ),
  );
  for (let k = 0; k < 2 * N; k++) {
    m.srcs.forEach(l => l.only(k % N));
    m.row.on(k % N);
    await s.wait(330);
  }
  m.row.on(-1);
}
/** 비행기 줄을 따라 굵은 선(색) */
const trace = (s: Stage, m: Mix, i: number, color: string, w = 9) =>
  PLANES[i].map(([x1, y1, x2, y2]) => s.el("line", { x1, y1, x2, y2, stroke: color, "stroke-width": w, "stroke-linecap": "round", opacity: 0.55 }, m.marks));
const gone = async (s: Stage, es: Element[], ms: number) => {
  await s.tween(ms, v => es.forEach(e => setOp(e, 0.55 * (1 - v))));
  es.forEach(e => e.remove());
};

async function stackFine(s: Stage) {
  const m = await mixScene(s, "fine");
  await lead(s, m);
  m.srcs.forEach(l => l.only(ME));
  m.row.tag(ME, t("기준", "Base"), WARN);
  m.say(t("섬세하게", "Fine"), OK);
  s.say(
    t(
      `섬세하게는 옆 장을 이 장과 비교해서 비슷한 곳만 섞어요. <span class="r">빨간 곳</span>은 달라서 빼요.`,
      `Fine compares each neighbor with this frame and blends only the parts that match. <span class="r">The red parts</span> differ, so it skips them.`,
    ),
  );
  await s.wait(1500);
  let k = 0;
  for (const i of [2, 4, 1, 5, 0, 6]) {
    m.row.on(i);
    const red = trace(s, m, i, RED);
    await s.wait(k < 3 ? 800 : 400);
    m.row.tag(i, "✓");
    const from = k / 6;
    k++;
    await s.tween(400, v => m.ends.forEach(e => setOp(e, from + v / 6)));
    await gone(s, red, 250);
  }
  m.row.on(-1);
  s.say(
    t(
      `비행기는 이 장에 찍힌 그대로 남고, 하늘은 7장이 섞여 <span class="g">매끈해졌어요.</span> 밤하늘은 대부분 이 방식이면 돼요.`,
      `The plane stays as it is in this frame, and the sky is <span class="g">smooth</span> because it is a blend of 7 frames. Fine works for most night skies.`,
    ),
  );
}

async function stackStrong(s: Stage) {
  const m = await mixScene(s, "strong");
  await lead(s, m);
  m.say(t("강하게", "Strong"), OK);
  s.say(
    t(
      `강하게는 7장에서 같은 자리를 비교해요. 비행기는 한 자리에 <span class="y">한 장만</span> 찍혀 있어요.`,
      `Strong compares the same spot in all 7 frames. The plane is at any one spot in <span class="y">only one frame</span>.`,
    ),
  );
  const lines: Element[] = [];
  for (let n = 1; n <= N; n++) {
    m.srcs.forEach(l => l.mean(n));
    m.row.on(n - 1);
    lines.push(...trace(s, m, n - 1, WARN));
    await s.wait(420);
  }
  m.row.on(-1);
  await s.wait(900);
  s.say(t(`한 장에서만 튀는 빛은 깎아 내고 섞어요.`, `It cuts down light that stands out in a single frame, then blends.`));
  await Promise.all([gone(s, lines, 1400), s.tween(1400, v => m.ends.forEach(e => setOp(e, v)))]);
  await s.wait(1200);
  s.say(
    t(
      `<span class="g">비행기가 지워졌어요.</span> 위성이나 차 불빛도 지워지니, 남기고 싶으면 섬세하게를 쓰세요.`,
      `<span class="g">The plane is gone.</span> Satellites and car lights go too. To keep them, use Fine.`,
    ),
  );
}

async function stackMean(s: Stage) {
  const m = await mixScene(s, "mean");
  await lead(s, m);
  s.say(t(`평균은 비교하지 않고 7장을 똑같이 섞어요.`, `Average blends all 7 frames equally, without comparing them.`));
  m.say(t("평균", "Average"), WARN);
  for (let n = 1; n <= N; n++) {
    m.srcs.forEach(l => l.mean(n));
    m.row.on(n - 1);
    m.row.tag(n - 1, "1/7", AC);
    await s.wait(600);
  }
  m.row.on(-1);
  await s.tween(700, v => m.ends.forEach(e => setOp(e, v)));
  PLANES.flat()
    .filter(([x1, y1, x2, y2]) => Math.hypot(x2 - x1, y2 - y1) > 45)
    .forEach(([x1, y1, x2, y2]) =>
      s.el(
        "rect",
        {
          x: -12,
          y: -11,
          width: Math.hypot(x2 - x1, y2 - y1) + 24,
          height: 22,
          rx: 11,
          fill: "none",
          stroke: RED,
          "stroke-width": 2,
          "stroke-dasharray": "6 5",
          transform: `translate(${x1},${y1}) rotate(${(Math.atan2(y2 - y1, x2 - x1) * 180) / Math.PI})`,
        },
        m.marks,
      ),
    );
  s.say(
    t(
      `가장 빠르지만 비행기가 <span class="r">희미한 줄로</span> 여러 개 남아요. 지나가는 빛이 없을 때 쓰세요.`,
      `It is the fastest, but the plane leaves <span class="r">several faint lines</span>. Use it when nothing passes through the scene.`,
    ),
  );
}

// ---------------- 잔상: 맨 앞장부터 차례로 ----------------
const KEEP = 0.9; // 이 그림의 잔상 길이(lab/make_story_pics.py ECHO_DECAY). 기본 0.6 은 밝은 하늘에 꼬리가 묻힘
/** 잔상 7장의 k 번째 비행기 선. 이 장(6) = 섞기 7장의 다섯째(PLANES[4]), 처음 두 장은 아직 화면 밖 */
const planeAt = (k: number) => PLANES[k - 2]?.reduce((a, b) => (b[0] + b[1] > a[0] + a[1] ? b : a));
function planeName(s: Stage, parent: Element, k: number, name: string, color: string) {
  const [x1, y1, x2, y2] = planeAt(k)!,
    x = (x1 + x2) / 2 + 14,
    y = Math.min((y1 + y2) / 2 + 24, PIC_H - 10);
  const g = s.el("g", {}, parent),
    bg = s.el("rect", { x, y: y - 16, height: 23, rx: 7, fill: "#000b" }, g);
  const tx = s.txt(name, { x: x + 8, y, "font-size": 14, fill: color }, g) as SVGTextElement;
  bg.setAttribute("width", String(tx.getComputedTextLength() + 16));
  return g;
}
async function echoScene(s: Stage) {
  const acc = ["echo_0", ...Array.from({ length: N - 1 }, (_, i) => `echo_a${i + 1}`)],
    dim = Array.from({ length: N - 1 }, (_, i) => `echo_d${i + 1}`);
  await preload(s, [...seven("echo"), ...acc, ...dim, "echo_done"]);
  const row = strip(s, seven("echo"), N - 1),
    big = stageBox(s);
  return {
    row,
    big,
    src: new Layers(s, big, seven("echo"), full),
    sum: new Layers(s, big, acc, full),
    low: new Layers(s, big, dim, full),
    end: s.el("image", { href: pic("echo_done"), ...full, opacity: 0 }, big),
    say: badge(s, big),
  };
}
type Echo = Awaited<ReturnType<typeof echoScene>>;

/** k 번째 장을 쌓음: 쌓은 그림 옅게 → 다음 장과 자리마다 밝은 쪽만 */
async function echoStep(s: Stage, c: Echo, k: number) {
  const slow = k <= 2 ? 1 : 0.5;
  const share = (added: boolean) => {
    for (let i = 0; i < k; i++) c.row.tag(i, Math.round(100 * KEEP ** (k - i)) + "%", OK);
    if (added) c.row.tag(k, "100%", WARN);
  };
  if (k === 1) s.say(t(`먼저 90%로 어둡게 해요.`, `First it dims that frame to 90%.`));
  else if (k === 2) s.say(t(`쌓은 그림을 다시 90%로 어둡게 해요.`, `It dims the result to 90% again.`));
  else if (k === 3)
    s.say(
      t(
        `이 장까지 되풀이해요. 오래된 빛은 여러 번 어두워져서 더 흐려요.`,
        `This repeats up to the current frame. Older light has been dimmed more times, so it is fainter.`,
      ),
    );
  c.say(t("어둡게 하기", "Dim"), "#fff");
  share(false);
  const d = c.low.imgs[k - 1],
    a = c.sum.imgs[k];
  await fadeIn(s, d, 700 * slow);
  await s.wait((k <= 2 ? 1100 : 500) * slow);
  if (k <= 2)
    s.say(
      t(
        `다음 장을 포개고 자리마다 <span class="y">더 밝은 쪽</span>을 남겨요.`,
        `It adds the next frame and keeps <span class="y">whichever is brighter</span> at each spot.`,
      ),
    );
  c.row.on(k);
  share(true);
  c.say(t("밝은 쪽 남기기", "Keep the brighter"), WARN);
  c.big.insertBefore(a, d.nextSibling);
  await fadeIn(s, a, 700 * slow);
  await s.wait((k <= 2 ? 1500 : 700) * slow);
  if (k < N - 1) c.big.insertBefore(c.low.imgs[k], a.nextSibling);
}

async function stackEcho(s: Stage) {
  const c = await echoScene(s);
  s.say(
    t(
      `잔상은 <span class="y">비행기</span>가 지나온 길을 꼬리로 남겨요. 이 장과 그 앞의 6장을 써요.`,
      `Echo leaves a tail along the path of <span class="y">a plane</span>. It uses this frame and the 6 before it.`,
    ),
  );
  for (let k = 0; k < N; k++) {
    c.src.only(k);
    c.row.on(k);
    const name = planeAt(k) && planeName(s, c.big, k, t("비행기", "Plane"), WARN);
    await s.wait(k < 2 ? 450 : 700);
    name?.remove();
  }
  c.sum.only(0);
  c.row.on(0);
  c.row.tag(0, "100%", WARN);
  c.say(t("가장 오래된 장", "Oldest frame"));
  s.say(t(`가장 오래된 장부터 쌓아요.`, `It starts from the oldest frame.`));
  await s.wait(1500);
  for (let k = 1; k < N; k++) await echoStep(s, c, k);

  c.row.on(-1);
  c.say(t("잔상", "Echo"), OK);
  await fadeIn(s, c.end, 700);
  planeName(s, c.big, N - 1, t("이 장 100%", "This frame 100%"), WARN);
  planeName(s, c.big, N - 2, t("1장 전 90%", "1 before 90%"), OK);
  planeName(s, c.big, N - 3, t("2장 전 81%", "2 before 81%"), OK);
  s.say(
    t(
      `이 장의 비행기는 그대로이고 <span class="g">지나온 길이 꼬리로</span> 남았어요. 위성이나 차 불빛에도 꼬리가 생겨요.`,
      `The plane in this frame is unchanged, and <span class="g">its path is now a tail</span>. Satellites and car lights get tails too.`,
    ),
  );
  await s.wait(4200);
  s.say(
    t(
      `꼬리는 잔상 길이로 조절해요. 기본값은 0.6인데, 이 장면은 하늘이 밝아서 0.9(90%)로 올렸어요.`,
      `Use Echo length to adjust the tail. The default is 0.6. This sky is bright, so it is set to 0.9 (90%) here.`,
    ),
  );
}

// ---------------- 차 불빛 비교 ----------------
/** 진짜 차 불빛 장면: 방식 단추로 바꿔 보며 한 장씩 재생. 그림 = car_<방식>.jpg(580×290 장 12개 가로로) */
const CAR_FRAMES = 12,
  CAR_W = 580,
  CAR_H = 290,
  CAR_TOP = 24, // 그림은 화면 폭 720×360 으로 키워 보임
  CAR_BTN = CAR_TOP + 360 + 14;
const CAR_WAYS: [string, string][] = [
  ["similar", t("섬세하게", "Fine")],
  ["reject", t("강하게", "Strong")],
  ["mean", t("평균", "Average")],
  ["echo", t("잔상", "Echo")],
];
async function stackCars(s: Stage) {
  s.say(
    t(
      `차 불빛 장면이에요. 아래 이름을 눌러 방식을 바꿔 보세요. 잔상을 고르면 지나간 불빛이 꼬리로 남아요.`,
      `A scene with car lights. Click a name below to change the mode. With Echo, lights that have passed leave a tail.`,
    ),
  );
  const view = s.el("svg", { y: CAR_TOP, width: 720, height: 360, viewBox: `0 0 ${CAR_W} ${CAR_H}` });
  const im = s.el("image", { width: CAR_W * CAR_FRAMES, height: CAR_H }, view);
  const btns = CAR_WAYS.map(([file, name], i) => {
    const g = s.el("g", { cursor: "pointer" }),
      x = 8 + i * 178;
    const r = s.el("rect", { x, y: CAR_BTN, width: 170, height: 36, rx: 8 }, g);
    const t = s.txt(name, { x: x + 85, y: CAR_BTN + 23, "text-anchor": "middle" }, g);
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
  [t("섬세하게", "Fine"), stackFine],
  [t("강하게", "Strong"), stackStrong],
  [t("평균", "Average"), stackMean],
  [t("잔상", "Echo"), stackEcho],
  [t("차 불빛 비교", "Compare car lights"), stackCars],
];
