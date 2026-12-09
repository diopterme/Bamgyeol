// 앱 ⓘ 애니메이션을 README 용 움직이는 webp 로 찍음 → .github/readme/<언어>_<이름>.webp
//   npm run dev 를 켜 두고: node scripts/record_story.ts [이름 …]   (없으면 전부, img2webp 필요)
// story.html 의 가짜 시계를 STEP ms 씩 넘기며 한 장씩 찍어, 컴퓨터가 느려도 속도가 고름.
import { execFileSync, spawn } from "node:child_process";
import { mkdtempSync, mkdirSync, rmSync, statSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

const ALL = ["why", "star", "motion", "fine", "strong", "average", "echo", "flicker"];
const PAGE = process.env.STORY_URL ?? "http://localhost:5173/story.html",
  CHROME = process.env.CHROME ?? "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
  OUT = join(import.meta.dirname, "../../.github/readme"),
  STEP = 100,
  HOLD = 3500, // 마지막 장 머무는 시간
  SCALE = 1.25,
  MAX_S = 90;

type Cdp = { send: (method: string, params?: object) => Promise<any>; close: () => void };
async function open(port: number): Promise<Cdp> {
  let pages: { type: string; webSocketDebuggerUrl: string }[] = [];
  for (let i = 0; i < 100 && !pages.length; i++) {
    await new Promise(r => setTimeout(r, 100));
    pages = await fetch(`http://127.0.0.1:${port}/json`)
      .then(r => r.json())
      .catch(() => []);
  }
  const ws = new WebSocket(pages.find(p => p.type === "page")!.webSocketDebuggerUrl);
  await new Promise(r => (ws.onopen = r));
  const wait = new Map<number, (v: any) => void>();
  let id = 0;
  ws.onmessage = e => {
    const m = JSON.parse(String(e.data));
    if (m.error) throw new Error(m.error.message);
    wait.get(m.id)?.(m.result);
  };
  return {
    send: (method, params = {}) =>
      new Promise(r => {
        wait.set(++id, r);
        ws.send(JSON.stringify({ id, method, params }));
      }),
    close: () => ws.close(),
  };
}

async function record(c: Cdp, name: string, lang: string, dir: string) {
  const js = async (expression: string) => (await c.send("Runtime.evaluate", { expression, awaitPromise: true, returnByValue: true })).result.value;
  await c.send("Page.navigate", { url: `${PAGE}?c=${name}` });
  let h = 0;
  for (let i = 0; i < 100 && !h; i++) {
    await new Promise(r => setTimeout(r, 100));
    h = (await js("window.__ready")) ?? 0;
  }
  if (!h) throw new Error(`${name}: 화면이 안 뜸`);
  const shoot = async (): Promise<string> =>
    (await c.send("Page.captureScreenshot", { format: "png", clip: { x: 0, y: 0, width: 720, height: h, scale: 1 } })).data;
  // 사진을 다 받아야 첫 문장이 뜸. 그 전에 찍으면 첫 장이 까맣게 나옴
  for (let i = 0; !(await js("document.getElementById('say').textContent")); i++) {
    if (i > 200) throw new Error(`${name}: 사진을 못 받음`);
    await js("__step(10)");
    await new Promise(r => setTimeout(r, 100));
  }
  await shoot(); // 크롬을 켜고 처음 찍는 한 장은 아직 안 그려진 화면일 수 있어 버림
  await new Promise(r => setTimeout(r, 500));
  const shots: { file: string; ms: number }[] = [];
  let last = "";
  for (let t = 0, done = false; !done; t += STEP) {
    if (t > MAX_S * 1000) throw new Error(`${name}: ${MAX_S}초가 넘음`);
    done = await js(`__step(${STEP})`);
    const fail = await js("window.__fail");
    if (fail) throw new Error(`${name}: ${fail}`);
    const data = await shoot();
    if (data === last) shots.at(-1)!.ms += STEP;
    else {
      const file = join(dir, `${String(shots.length).padStart(4, "0")}.png`);
      writeFileSync(file, Buffer.from(data, "base64"));
      shots.push({ file, ms: STEP });
    }
    last = data;
  }
  shots.at(-1)!.ms += HOLD;
  const out = join(OUT, `${lang}_${name}.webp`);
  execFileSync(
    "img2webp",
    ["-loop", "0", "-kmin", "3", "-kmax", "6", "-lossy", "-q", "78", "-m", "4", ...shots.flatMap(s => ["-d", String(s.ms), s.file]), "-o", out],
    {
      stdio: "pipe",
    },
  );
  console.log(`${lang}_${name}: ${shots.length}장 ${(shots.reduce((a, s) => a + s.ms, 0) / 1000).toFixed(1)}초 ${(statSync(out).size / 1e6).toFixed(2)}MB`);
}

const names = process.argv.slice(2).length ? process.argv.slice(2) : ALL;
for (const [lang, locale, port] of [
  ["ko", "ko-KR", 9341],
  ["en", "en-US", 9342],
] as const) {
  const tmp = mkdtempSync(join(tmpdir(), "story-"));
  const chrome = spawn(CHROME, [
    "--headless=new",
    `--remote-debugging-port=${port}`,
    `--user-data-dir=${tmp}/profile`,
    `--lang=${locale}`,
    `--accept-lang=${locale}`,
    `--force-device-scale-factor=${SCALE}`,
    "--window-size=720,700",
    "about:blank",
  ]);
  try {
    const c = await open(port);
    for (const n of names) {
      const dir = process.env.STORY_KEEP ? join(process.env.STORY_KEEP, `${lang}_${n}`) : join(tmp, n);
      mkdirSync(dir, { recursive: true });
      await record(c, n, lang, dir);
    }
    c.close();
  } finally {
    chrome.kill();
    await new Promise(r => chrome.once("exit", r));
    rmSync(tmp, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
  }
}
