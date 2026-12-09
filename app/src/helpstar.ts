// 별 정렬 ⓘ 대본: 별 하나를 눈으로 따라감 → 그냥 겹치면 여러 개 → 한 장의 하늘만 오려 별을 맞춤 → 나머지도 → 비교.
// 움직임이 보이게 7장마다 한 장씩 고른 진짜 사진(lab/make_story_pics.py star_scene).
import { HC, fadeIn, type Stage } from "./helppics";
import { Layers, ME, N, PIC_H, badge, pic, preload, setOp, seven, stageBox, strip } from "./helpscene";
import { t } from "./i18n";
import { STAR } from "./storydata";

const { RED, OK, WARN, AC } = HC,
  ORANGE = "#e8913a";
const full = { width: 720, height: PIC_H };
const ridge = STAR.ridge.map(p => p.join(",")).join(" L"),
  SKY = `M0,0 L${ridge} L720,0 Z`,
  GROUND = `M0,${PIC_H} L${ridge} L720,${PIC_H} Z`;
const [SX, SY] = STAR.track[ME]; // 기준 사진에서 그 별 자리
const no = (i: number) => t(`${i + 1}번`, `No. ${i + 1}`);
const mat = (m: number[], v: number) => `matrix(${m.map((x, i) => (i === 0 || i === 3 ? 1 + (x - 1) * v : x * v)).join(" ")})`;

/** 검은 바탕 이름표(가운데 정렬) */
function note(s: Stage, parent: Element, text: string, x: number, y: number, color: string) {
  const g = s.el("g", {}, parent);
  const bg = s.el("rect", { y: y - 17, height: 25, rx: 8, fill: "#000c" }, g);
  const w = (s.txt(text, { x, y, "text-anchor": "middle", "font-size": 15, fill: color }, g) as SVGTextElement).getComputedTextLength() + 18;
  bg.setAttribute("x", String(x - w / 2));
  bg.setAttribute("width", String(w));
  return g;
}
const ring = (s: Stage, parent: Element, x: number, y: number, color: string, r = 13) =>
  s.el("circle", { cx: x, cy: y, r, fill: "none", stroke: color, "stroke-width": 3 }, parent);

async function scene(s: Stage) {
  await preload(s, [...seven("star"), "star_plain", "star_done", ...["plain_s", "plain_g", "done_s", "done_g"].map(n => "star_" + n)]);
  const row = strip(s, seven("star"), ME, i => (i === ME ? t("4번 (기준)", "No. 4 (base)") : no(i))),
    big = stageBox(s);
  const all = new Layers(s, big, seven("star"), full),
    done = s.el("image", { href: pic("star_done"), ...full, opacity: 0 }, big),
    marks = s.el("g", {}, big);
  return { row, big, all, done, marks, say: badge(s, big) };
}
type Sc = Awaited<ReturnType<typeof scene>>;

/** 1. 별 하나를 따라감: 지나온 자리에 점을 남김 */
async function follow(s: Stage, c: Sc) {
  s.say(
    t(
      `노이즈를 줄이려고 7장을 겹치려는데, 산은 제자리이고 <span class="y">별은 조금씩 움직여요.</span>`,
      `We want to stack 7 photos to reduce noise. The hills stay still, but <span class="y">the stars move a little</span>.`,
    ),
  );
  c.say(t("움직임이 보이게 간격을 벌린 사진", "Photos spaced out to show the motion"));
  const g = s.el("g", {}, c.marks);
  note(s, g, t("산은 제자리", "Hills stay put"), 372, 380, OK);
  const me = ring(s, g, ...(STAR.track[0] as [number, number]), WARN);
  note(s, g, t("이 별을 보세요", "Watch this star"), SX, SY + 62, WARN);
  for (let k = 0; k < 2 * N; k++) {
    const i = k % N,
      [x, y] = STAR.track[i];
    c.all.only(i);
    c.row.on(i);
    me.setAttribute("cx", String(x));
    me.setAttribute("cy", String(y));
    await s.wait(k === 0 ? 1500 : 550);
  }
  c.row.on(-1);
  await s.wait(500);
  g.remove();
}

/** 2. 안 맞추고 겹침: 별 하나가 일곱 자리에 */
async function plain(s: Stage, c: Sc) {
  s.say(
    t(`그대로 겹치면 <span class="r">별 하나가 일곱 군데에</span> 찍혀요.`, `Stacked as they are, <span class="r">one star shows up in seven places</span>.`),
  );
  for (let n = 1; n <= N; n++) {
    c.all.mean(n);
    c.row.on(n - 1);
    c.say(t(`그냥 ${n}장 겹침`, `${n} stacked as is`), RED);
    await s.wait(380);
  }
  c.row.on(-1);
  const g = s.el("g", { opacity: 0 }, c.marks),
    at = { x: 376, y: 70, width: 320, height: 180 };
  const [zx, zy, zw, zh] = STAR.zoom;
  s.el("rect", { x: zx, y: zy, width: zw, height: zh, fill: "none", stroke: "#fff", "stroke-width": 2 }, g);
  s.el("line", { x1: zx + zw, y1: SY, x2: at.x, y2: SY, stroke: "#fff", "stroke-width": 1.5 }, g);
  s.el("rect", { ...at, fill: "#000" }, g);
  s.el("image", { href: pic("star_plain_s"), ...at }, g);
  s.el("rect", { ...at, fill: "none", stroke: "#fff", "stroke-width": 3 }, g);
  STAR.track.forEach(([x, y]) => ring(s, g, at.x + ((x - zx) * at.width) / zw, at.y + ((y - zy) * at.height) / zh, RED, 9));
  note(s, g, t("크게 보면", "Zoomed in"), at.x + 160, at.y + at.height + 4, "#fff");
  await fadeIn(s, g, 500);
  await s.wait(3000);
  g.remove();
}

/** 하늘만 오려 낸 종이 한 장(옮기기 전 자리) */
function sheet(s: Stage, parent: Element, i: number) {
  const g = s.el("g", {}, parent),
    cut = s.el("g", { "clip-path": "url(#hs-sky)" }, g);
  const im = s.el("image", { href: pic(`star_${i}`), ...full, preserveAspectRatio: "none" }, cut);
  s.el("path", { d: SKY, fill: "none", stroke: "#fff", "stroke-width": 3, "stroke-dasharray": "9 6" }, g);
  ring(s, g, ...(STAR.track[i] as [number, number]), AC);
  return { g, im, slide: (v: number) => g.setAttribute("transform", mat(STAR.mats[i], v)) };
}

/** 어긋난 두 별을 크게: 기준 사진 위에 i 번 하늘을 같은 만큼 밀어 보여 줌 */
function closeUp(s: Stage, parent: Element, i: number) {
  const W = 290,
    H = 190,
    X = 400,
    Y = 70,
    Z = 3.4,
    [x, y] = STAR.track[i];
  const g = s.el("g", {}, parent);
  s.el("rect", { x: X, y: Y, width: W, height: H }, s.el("clipPath", { id: "hs-close" }, g));
  const view = s.el("g", { "clip-path": "url(#hs-close)" }, g);
  const world = s.el("g", { transform: `translate(${X + W / 2},${Y + H / 2}) scale(${Z}) translate(${-(x + SX) / 2},${-(y + SY) / 2})` }, view);
  s.el("image", { href: pic(`star_${ME}`), ...full }, world);
  const top = s.el("g", {}, world);
  s.el("image", { href: pic(`star_${i}`), ...full, opacity: 0.55 }, top);
  s.el("circle", { cx: x, cy: y, r: 5, fill: "none", stroke: AC, "stroke-width": 1 }, top);
  s.el("circle", { cx: SX, cy: SY, r: 6, fill: "none", stroke: WARN, "stroke-width": 1 }, world);
  s.el("rect", { x: X, y: Y, width: W, height: H, fill: "none", stroke: "#fff", "stroke-width": 3 }, g);
  note(s, g, t("크게 보면", "Zoomed in"), X + W / 2, Y + H + 4, "#fff");
  const px = (v: number, mid: number, c: number) => c + (v - mid) * Z;
  const names = s.el("g", {}, g);
  note(s, names, t("7번의 별", "Star in No. 7"), px(x, (x + SX) / 2, X + W / 2), px(y, (y + SY) / 2, Y + H / 2) + 44, AC);
  note(s, names, t("4번의 별", "Star in No. 4"), px(SX, (x + SX) / 2, X + W / 2), px(SY, (y + SY) / 2, Y + H / 2) - 32, WARN);
  return { g, names, slide: (v: number) => top.setAttribute("transform", mat(STAR.mats[i], v)) };
}

/** 3. 하늘·땅 나누기 → 7번 사진의 하늘만 밀어 별을 포갬 */
async function slideOne(s: Stage, c: Sc) {
  c.all.only(ME);
  c.say(t("별 정렬", "Star align"), OK);
  s.say(
    t(
      `별 정렬은 먼저 사진을 <span class="o">하늘</span>과 <span class="g">땅</span>으로 나눠요.`,
      `Star align first splits the photo into <span class="o">sky</span> and <span class="g">ground</span>.`,
    ),
  );
  s.el("path", { d: SKY }, s.el("clipPath", { id: "hs-sky" }, c.marks));
  const split = s.el("g", { opacity: 0 }, c.marks);
  s.el("path", { d: SKY, fill: ORANGE, opacity: 0.4 }, split);
  s.el("path", { d: GROUND, fill: OK, opacity: 0.4 }, split);
  s.el("path", { d: "M" + ridge, fill: "none", stroke: WARN, "stroke-width": 3 }, split);
  note(s, split, t("하늘", "Sky"), 360, 190, ORANGE);
  note(s, split, t("땅", "Ground"), 372, 388, OK);
  await fadeIn(s, split, 600);
  await s.wait(2000);
  await s.tween(400, v => setOp(split, 1 - v));

  // 산을 맨 위에 한 번 더 깔아, 오려 낸 하늘이 산 뒤로 밀리게 함
  s.el("path", { d: GROUND }, s.el("clipPath", { id: "hs-ground" }, c.marks));
  c.big.insertBefore(s.el("image", { href: pic(`star_${ME}`), ...full, "clip-path": "url(#hs-ground)" }, c.big), c.marks.nextSibling);
  const last = N - 1,
    p = sheet(s, c.marks, last),
    target = ring(s, c.marks, SX, SY, WARN);
  c.row.on(last);
  setOp(p.im, 0.6);
  const near = closeUp(s, c.marks, last);
  s.say(
    t(
      `7번 사진에서 하늘만 오려 4번 사진에 올렸어요. <span class="r">두 별이 어긋나 있어요.</span>`,
      `Here the sky of No. 7 lies on top of No. 4. <span class="r">The two stars don't line up yet</span>.`,
    ),
  );
  await fadeIn(s, p.g, 600);
  await s.wait(3000);
  s.say(t(`<span class="g">두 별이 포개질 때까지</span> 하늘을 밀어요.`, `The app slides that sky <span class="g">until the two stars overlap</span>.`));
  near.names.remove();
  await s.wait(500);
  await s.tween(2600, v => {
    p.slide(v);
    near.slide(v);
  });
  target.setAttribute("stroke", OK);
  target.setAttribute("r", "19");
  const ok = note(s, c.marks, t("딱 맞음", "Lined up"), SX, SY + 48, OK);
  c.row.tag(last, "✓");
  await s.wait(1500);
  s.say(t(`땅은 움직이지 않았으니 그대로 둬요.`, `The ground didn't move, so it stays where it is.`));
  near.g.remove();
  const still = s.el("g", { opacity: 0 }, c.big);
  s.el("path", { d: GROUND, fill: OK, opacity: 0.35 }, still);
  note(s, still, t("땅은 그대로", "Ground stays"), 372, 388, OK);
  await fadeIn(s, still, 400);
  await s.wait(1900);
  [ok, still, p.g].forEach(e => e.remove());
  return target;
}

/** 4. 나머지 다섯 장도 똑같이 → 겹친 결과 */
async function slideRest(s: Stage, c: Sc, target: Element) {
  s.say(t(`나머지 사진도 똑같이 맞춰요.`, `The app does the same with the other photos.`));
  for (const i of [5, 4, 2, 1, 0]) {
    c.row.on(i);
    const p = sheet(s, c.marks, i);
    setOp(p.im, 0.6);
    c.marks.appendChild(target);
    await s.wait(250);
    await s.tween(800, p.slide);
    c.row.tag(i, "✓");
    await s.wait(200);
    p.g.remove();
  }
  c.row.on(-1);
  target.remove();
  s.say(t(`다 맞춘 뒤에 겹치면 <span class="g">별이 한 점으로</span> 모여요.`, `Stacked after that, <span class="g">each star is a single point</span>.`));
  await fadeIn(s, c.done, 900);
  await s.wait(1800);
}

/** 5. 같은 자리 비교: 왼쪽 그냥 겹침, 오른쪽 별 정렬 */
async function compare(s: Stage, c: Sc) {
  const g = s.el("g", { opacity: 0 }, c.big),
    W = 357,
    H = 184,
    HEAD = 32;
  s.el("rect", { ...full, fill: "#0b0d12" }, g);
  const cols: [string, string, string][] = [
    ["plain", t("그냥 겹침", "Stacked as is"), RED],
    ["done", t("별 정렬", "Star align"), OK],
  ];
  cols.forEach(([file, name, color], i) => {
    const x = i * (W + 6);
    s.txt(name, { x: x + W / 2, y: 22, "text-anchor": "middle", "font-size": 18, fill: color }, g);
    ["s", "g"].forEach((k, j) => {
      const at = { x, y: HEAD + j * (H + 5), width: W, height: H };
      s.el("image", { href: pic(`star_${file}_${k}`), ...at, preserveAspectRatio: "xMidYMid slice" }, g);
      note(s, g, k === "s" ? t("별", "Stars") : t("땅", "Ground"), x + 40, k === "s" ? at.y + 27 : at.y + H - 14, "#fff");
    });
  });
  s.say(
    t(
      `왼쪽은 그냥 겹친 것, 오른쪽은 별 정렬로 겹친 것이에요. 땅은 둘 다 또렷해요.`,
      `Left is stacked as is, right is stacked with Star align. The ground is sharp in both.`,
    ),
  );
  await fadeIn(s, g, 600);
}

export async function alignStar(s: Stage) {
  const c = await scene(s);
  await follow(s, c);
  await plain(s, c);
  await slideRest(s, c, await slideOne(s, c));
  await compare(s, c);
}
