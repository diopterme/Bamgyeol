// 3 섞기·미리보기 ⓘ 그림 대본 ②: 미리보기 도구(보는 법·장면 줄) + 잡티 찾기. 진짜 사진 public/help.
import { HC, type Stage } from "./helppics";
import { KO, t } from "./i18n";
import type { Chapter } from "./helpstories";

const { OK, AC, WARN, RED, SUB } = HC;
const H = 340;

function pic(s: Stage, file: string, parent: Element = s.svg, h = H) {
  return s.el("image", { href: `/help/${file}.jpg`, width: 720, height: h, preserveAspectRatio: "xMidYMid slice" }, parent);
}
function tag(s: Stage, text: string, x: number, y: number, color = "#fff", anchor: "start" | "end" = "start") {
  const w = 18 + text.length * (KO ? 14 : 8); // 글자 폭 어림: 한글 ≈ 글자 크기, 영문 ≈ 0.55배
  const g = s.el("g");
  s.el("rect", { x: anchor === "start" ? x : x - w, y, width: w, height: 28, rx: 7, fill: "#000c" }, g);
  s.txt(text, { x: anchor === "start" ? x + 9 : x - 9, y: y + 19, "text-anchor": anchor, "font-size": 14, fill: color }, g);
  return g;
}
const clipRect = (s: Stage, id: string) => {
  const defs = s.el("defs");
  return s.el("rect", { x: 0, y: 0, width: 720, height: H }, s.el("clipPath", { id }, defs));
};

// ---------------- 보는 법 ----------------
async function viewSplit(s: Stage) {
  pic(s, "view_orig");
  const r = clipRect(s, "hv-c");
  pic(s, "view_after", s.el("g", { "clip-path": "url(#hv-c)" }));
  const ln = s.el("line", { y1: 0, y2: H, stroke: "#fff", "stroke-width": 2.5 });
  tag(s, t("원본", "Original"), 10, 10);
  tag(s, t("결과", "Result"), 710, 10, "#fff", "end");
  const at = (x: number) => {
    r.setAttribute("x", String(x));
    r.setAttribute("width", String(720 - x));
    ln.setAttribute("x1", String(x));
    ln.setAttribute("x2", String(x));
  };
  at(360);
  s.say(
    t(
      `왼쪽은 <b>원본</b>, 오른쪽은 <b>결과</b>예요. 가운데 선을 끌어 옮겨요.`,
      `Left is the <b>original</b>, right is the <b>result</b>. Drag the middle line to move it.`,
    ),
  );
  await s.wait(900);
  await s.tween(1300, t => at(360 + 220 * t));
  await s.tween(1800, t => at(580 - 440 * t));
  await s.tween(900, t => at(140 + 220 * t));
}
async function viewSide(s: Stage) {
  s.el("image", { href: "/help/view_orig.jpg", width: 356, height: H, preserveAspectRatio: "xMidYMid slice" });
  s.el("image", { href: "/help/view_after.jpg", x: 364, width: 356, height: H, preserveAspectRatio: "xMidYMid slice" });
  tag(s, t("원본", "Original"), 10, 10);
  tag(s, t("결과", "Result"), 374, 10);
  s.say(t(`같은 자리를 <b>나란히</b> 놓고 봐요.`, `See the same spot <b>side by side</b>.`));
}
async function viewOne(s: Stage) {
  pic(s, "view_after");
  tag(s, t("결과", "Result"), 10, 10);
  s.say(t(`<b>결과</b>만 크게 봐요.`, `See only the <b>result</b>, large.`));
}
async function viewDiff(s: Stage) {
  pic(s, "view_diff");
  tag(s, t("지운 것만 (4배 강조)", "Removed only (4x boosted)"), 10, 10);
  s.say(
    t(
      `<b>지운 것만</b> 보여 줘요. 고른 자글거림만 보이면 <b>잘 지운 것</b>이에요. 별이나 불빛 모양이 보이면 <b>너무 지운 것</b>이에요.`,
      `Shows <b>only what was removed</b>. If you see only even grain, <b>it did a good job</b>. If you see the shapes of stars or lights, <b>it removed too much</b>.`,
    ),
  );
}
export const viewCh: Chapter[] = [
  [t("반반", "Split"), viewSplit],
  [t("나란히", "Side by side"), viewSide],
  [t("한 장", "Single"), viewOne],
  [t("지운 것", "Removed"), viewDiff],
];

// ---------------- 장면 줄 ----------------
const T_Y = 190,
  T_H = 60,
  T_X = 30,
  T_W = 660;
function strip(s: Stage) {
  s.el("image", { href: "/help/frame.jpg", x: 150, y: 10, width: 300 * 1.4, height: 164, preserveAspectRatio: "xMidYMid slice" });
  for (let i = 0; i < 11; i++)
    s.el("image", { href: "/help/frame.jpg", x: T_X + i * 60, y: T_Y, width: 60, height: T_H, preserveAspectRatio: "xMidYMid slice" });
  s.el("rect", { x: T_X, y: T_Y, width: T_W, height: T_H, fill: "none", stroke: "#fff4" });
}
function playhead(s: Stage, x: number) {
  return s.el("rect", { x: x - 1.5, y: T_Y - 6, width: 3, height: T_H + 12, fill: "#fff" });
}
async function tlPick(s: Stage) {
  strip(s);
  const p = playhead(s, 120);
  s.txt(t("← → 키로 한 장씩", "← → keys: one frame at a time"), { x: 360, y: T_Y + T_H + 34, "text-anchor": "middle", fill: SUB });
  s.say(
    t(
      `줄을 눌러 <b>볼 장</b>을 골라요. 위 미리보기가 그 장으로 바뀌어요.`,
      `Click the timeline to pick <b>a frame to view</b>. The preview above switches to that frame.`,
    ),
  );
  await s.wait(700);
  await s.tween(1500, t => p.setAttribute("x", String(120 + 380 * t)));
  await s.tween(1000, t => p.setAttribute("x", String(500 - 200 * t)));
}
async function tlTest(s: Stage) {
  strip(s);
  const box = s.el("rect", { x: 150, y: T_Y - 3, width: 120, height: T_H + 6, fill: WARN, "fill-opacity": 0.15, stroke: WARN, "stroke-width": 3, rx: 3 });
  s.say(t(`<span class="y">노란 네모</span>를 끌어 시험할 50장을 골라요.`, `Drag the <span class="y">yellow box</span> to pick 50 frames to test.`));
  await s.tween(1200, t => box.setAttribute("x", String(150 + 240 * t)));
  await s.wait(400);
  const play = s.txt(t("▶ 반복 재생", "▶ Loop"), {
    x: 300,
    y: 100,
    "text-anchor": "middle",
    "font-size": 20,
    fill: "#fff",
    stroke: "#000",
    "stroke-width": 4,
    "paint-order": "stroke",
  });
  play.setAttribute("opacity", "0");
  s.say(t(`<b>이 구간 시험</b>을 누르면 그 50장만 진짜로 만들어요.`, `Press <b>Test this range</b> to really render just those 50 frames.`));
  await s.wait(1000);
  await s.tween(400, t => play.setAttribute("opacity", String(t)));
  s.say(
    t(
      `다 되면 위에서 <b>영상으로 반복 재생</b>해요. 전체를 만들기 전에 깜빡임과 움직임을 확인해요.`,
      `When it's done, it <b>plays on a loop as video</b> above. Check flicker and motion before making the whole thing.`,
    ),
  );
}
async function tlSpeed(s: Stage) {
  strip(s);
  const box = s.el("rect", { x: 335, y: T_Y - 3, width: 50, height: T_H + 6, fill: AC, "fill-opacity": 0.2, stroke: AC, "stroke-width": 3, rx: 3 });
  box.setAttribute("opacity", "0");
  await s.tween(400, t => box.setAttribute("opacity", String(t)));
  s.say(
    t(
      `<b>속도 재기</b>를 누르면 가운데 12장만 지금 설정으로 만들어 봐요.`,
      `Press <b>Measure speed</b> to try rendering just the middle 12 frames with the current settings.`,
    ),
  );
  await s.wait(1600);
  const t1 = s.txt(t("장당 걸린 시간에 전체 장 수를 곱해요", "Time per frame × total frames"), {
    x: 360,
    y: T_Y + T_H + 34,
    "text-anchor": "middle",
    fill: "#fff",
  });
  t1.setAttribute("opacity", "0");
  await s.tween(400, t => t1.setAttribute("opacity", String(t)));
  s.say(t(`<b>전체가 얼마나 걸릴지</b> 장면 줄 아래에 알려 줘요.`, `It shows <b>how long the whole job will take</b> below the timeline.`));
}
async function tlQueue(s: Stage) {
  strip(s);
  const job = s.el("g", { transform: "translate(210,270)" });
  s.el("rect", { width: 300, height: 44, rx: 8, fill: "#2a3040", stroke: OK, "stroke-width": 2 }, job);
  s.txt(t("지금 설정으로 전체 만들기", "Render all with current settings"), { x: 150, y: 28, "text-anchor": "middle", "font-size": 14 }, job);
  job.setAttribute("opacity", "0");
  s.say(
    t(
      `<b>작업 줄에 넣기</b>를 누르면 지금 설정으로 전체를 만드는 일을 작업 줄에 세워요.`,
      `Press <b>Add to queue</b> to put a job in the Queue that renders everything with the current settings.`,
    ),
  );
  await s.wait(800);
  await s.tween(500, t => job.setAttribute("opacity", String(t)));
  s.say(
    t(
      `앞 일이 끝나면 차례대로 시작해요. 진행은 <b>4 저장·작업</b> 탭에서 봐요.`,
      `It starts in turn after the jobs ahead of it finish. Watch progress in the <b>4 Save · Jobs</b> tab.`,
    ),
  );
}
export const timelineCh: Chapter[] = [
  [t("장 고르기", "Pick a frame"), tlPick],
  [t("구간 시험", "Test a range"), tlTest],
  [t("속도 재기", "Measure speed"), tlSpeed],
  [t("작업 줄에 넣기", "Add to queue"), tlQueue],
];

// ---------------- 잡티 찾기 방식 ----------------
async function dustMode(s: Stage, careful: boolean) {
  s.el("image", { href: "/help/frame.jpg", width: 720, height: 405 });
  const line = s.el("line", { x1: 440, y1: 40, x2: 640, y2: 96, stroke: "#fff", "stroke-width": 2.5, opacity: 0.9 });
  s.say(
    t(
      `<b>비행기 줄</b>이 지나갔어요. 앱이 <span class="g">잡티를 찾아요.</span>`,
      `A <b>plane trail</b> passed by. The app <span class="g">looks for specks</span>.`,
    ),
  );
  const ring = s.el("ellipse", { cx: 540, cy: 68, rx: 116, ry: 40, fill: "none", stroke: OK, "stroke-width": 2.5, "stroke-dasharray": "7 5", opacity: 0 });
  await s.wait(1200);
  await s.tween(500, t => ring.setAttribute("opacity", String(t)));
  const wrong = careful
    ? []
    : [
        [150, 70],
        [300, 130],
        [560, 190],
      ];
  const rings = wrong.map(([cx, cy]) => s.el("circle", { cx, cy, r: 16, fill: "none", stroke: RED, "stroke-width": 2.5, opacity: 0 }));
  await s.tween(500, t => rings.forEach(r => r.setAttribute("opacity", String(t))));
  await s.wait(700);
  await s.tween(600, t => {
    line.setAttribute("opacity", String(0.9 * (1 - t)));
    ring.setAttribute("opacity", String(1 - t));
  });
  s.say(
    careful
      ? t(
          `<b>꼼꼼하게</b>는 빠르게보다 <b>잘못 찾는 일이 적어요.</b> 시간은 같아요.`,
          `<b>Careful</b> makes <b>fewer mistakes</b> than Fast. It takes the same time.`,
        )
      : t(
          `<b>빠르게</b>는 진짜 별도 <span class="r">잡티로 잘못 찾을 수 있어요.</span>`,
          `<b>Fast</b> can <span class="r">mistake real stars for specks</span>.`,
        ),
  );
}
export const dustModeCh: Chapter[] = [
  [t("꼼꼼하게", "Careful"), s => dustMode(s, true)],
  [t("빠르게", "Fast"), s => dustMode(s, false)],
];
