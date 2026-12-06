// 자동 시험(VN_APP_AUTO=원본): 진짜 앱 창 안에서 열기 → 미리보기 → 손잡이 → 보는 법 → 준비 탭 → 작업 줄(멈춤·이어하기)
// 사람이 화면을 못 볼 때(잠긴 화면) 앱이 실제로 도는지 숫자로 확인. 결과는 VN_APP_AUTO_LOG 파일에 한 줄씩.
import { invoke, regionLog, skyFind, skyPaint, skyUndo, transportKind, type Job } from "./api";
import type { Ctx } from "./App";
import { OUT_DEF } from "./outdef";

const sleep = (ms: number) => new Promise(r => setTimeout(r, ms));
async function until(f: () => boolean, ms: number, what: string) {
  const t0 = Date.now();
  while (!f()) {
    if (Date.now() - t0 > ms) throw new Error(`시간 초과: ${what}`);
    await sleep(100);
  }
  return Date.now() - t0;
}

const log = (s: string) => invoke("auto_log", { line: s });

/** 미리보기 칸 그림 밝기(0~255 평균)·그린 점 비율 */
function canvasStats(): string {
  return [...document.querySelectorAll<HTMLCanvasElement>(".page.on .pvbox canvas:not(.ov)")]
    .map(c => {
      if (!c.width) return "빈 캔버스";
      const g = c.getContext("2d");
      if (!g) return `${c.width}×${c.height} HDR 캔버스`;
      const d = g.getImageData(0, 0, c.width, c.height).data;
      let sum = 0,
        drawn = 0;
      for (let i = 0; i < d.length; i += 4) {
        sum += d[i] + d[i + 1] + d[i + 2];
        if (d[i + 3]) drawn++;
      }
      return `${c.width}×${c.height} 밝기 ${(sum / 3 / (d.length / 4)).toFixed(1)} 그린 곳 ${((drawn / (d.length / 4)) * 100).toFixed(0)}%`;
    })
    .join(" | ");
}

/** 준비 탭 겹쳐 보기 캔버스에서 주황(하늘)으로 칠한 곳 비율 */
function skyShare(): string {
  const c = document.querySelector<HTMLCanvasElement>(".page.on .pvbox canvas.ov");
  if (!c?.width) return "겹쳐 보기 없음";
  const d = c.getContext("2d")!.getImageData(0, 0, c.width, c.height).data;
  let sky = 0;
  for (let i = 0; i < d.length; i += 4) if (d[i] > 200 && d[i + 2] < 160 && d[i + 3] > 60) sky++; // 주황 칠
  return `하늘 ${((sky / (d.length / 4)) * 100).toFixed(1)}%`;
}

/** 다음 미리보기 결과(설정 있는 것)를 기다림 */
async function nextResult(what: string, n: number, ms = 60000) {
  await until(() => regionLog.slice(n).some(r => !r.orig) && !document.querySelector(".page.on .busy"), ms, what);
  const rs = regionLog.slice(n);
  const err = rs.find(r => r.err);
  await sleep(300);
  log(
    `${what}: ${rs.map(r => `${r.orig ? "원본" : "결과"}${r.rough ? "(대략)" : ""} ${r.w}×${r.h} ${r.ms.toFixed(0)}ms`).join(", ")}${err ? " 오류 " + err.err : ""} · ${canvasStats()}`,
  );
}

const click = (sel: string, text?: string) => {
  const el = [...document.querySelectorAll<HTMLElement>(sel)].find(e => !text || e.textContent?.includes(text));
  if (!el) throw new Error(`못 찾음: ${sel} ${text ?? ""}`);
  el.click();
};

type Get = () => Ctx;

/** 열기 → 훑기 → 3초 세고 정렬로 */
async function openPhase(get: Get, target: string, t0: number) {
  get().openPath(target);
  await until(() => get().ready, 300000, "훑기");
  const c0 = get();
  log(
    `훑기 끝 ${((Date.now() - t0) / 1000).toFixed(1)}초: ${c0.info!.width}×${c0.info!.height} ${c0.info!.frames}장, 깜빡임 칸 ${c0.flk!.gy}×${c0.flk!.gx}, 하늘 ${c0.flk!.has_sky}, 탭 ${c0.tab}, 가운데 장 그림 ${c0.pic ? `${c0.pic.w}×${c0.pic.h}` : "없음"}, 단계 ${Object.entries(
      c0.scan!.at,
    )
      .map(([k, v]) => `${k} ${((v - t0) / 1000).toFixed(1)}`)
      .join(" · ")}`,
  );
  await until(() => get().tab === "prep", 10000, "3초 세고 정렬로");
  log(`정렬로 넘어감 ${((Date.now() - t0) / 1000).toFixed(1)}초`);
}

/** 섞기 탭: 처음 미리보기 · 깜빡임 재기(그만두기 → 다시) · 손잡이 바꾸기 */
async function previewPhase(get: Get, t0: number) {
  get().setTab("adj");
  let n = 0; // 처음 미리보기는 이미 왔을 수도
  await nextResult("처음 미리보기(반반, 화면 맞춤)", n);
  await until(() => !!get().th?.n, 120000, "훑기 전 장면 줄 그림");
  log(`훑기 전 장면 줄 그림 ${get().th!.n}장 ${get().th!.tw}×${get().th!.th} ${((Date.now() - t0) / 1000).toFixed(1)}초`);
  // 밝기 먼저 훑기 → 그래프·장면 그림, 미리보기를 전체로 잰 깜빡임으로 다시
  // 깜빡임 재기 그만두기 → 1초 뒤에도 그래프 없음 → 다시 처음부터
  get().scanAll();
  await until(() => (get().full?.done ?? 0) > 0, 60000, "깜빡임 재기 시작");
  get().stopScan();
  await sleep(1500);
  log(`깜빡임 재기 그만두기: 재는 중 ${!!get().full} · 전체 값 ${!!get().flk?.full}`);
  n = regionLog.length;
  const t1 = Date.now();
  get().scanAll();
  await until(() => !!get().flk?.full, 3600000, "밝기 먼저 훑기");
  log(`밝기 먼저 훑기 ${((Date.now() - t1) / 1000).toFixed(1)}초: 그래프 ${get().flk!.means.length}장`);
  await nextResult("전체로 잰 깜빡임으로 다시", n);
  await until(() => !!get().th?.n, 20000, "장면 줄 그림");
  log(`장면 줄 그림 ${get().th!.n}장 ${get().th!.tw}×${get().th!.th}`);
  n = regionLog.length;
  get().setA("luma_amount", 2);
  await nextResult("다듬기 세기 2.0", n);
  n = regionLog.length;
  get().setA("window", 9);
  await nextResult("겹칠 장 수 9", n, 300000); // 9K 사진 16GB 맥은 1분 넘음
  n = regionLog.length;
  get().setA("window", undefined);
  get().setA("luma_amount", undefined);
  await nextResult("되돌림(기억한 것)", n);
  n = regionLog.length;
  get().setA("flicker_cells", 20);
  await nextResult("깜빡임 칸 20", n, 300000);
  n = regionLog.length;
  get().setA("flicker_cells", undefined);
  await nextResult("깜빡임 칸 되돌림", n);
}

/** 보는 법 · 확대 · 옮기기 · 원래 크기 · 장 옮기기 */
async function viewPhase(get: Get) {
  let n: number;
  click(".pvctl .vseg button", "지운 것");
  await sleep(1500);
  log(`지운 것만 보기 · ${canvasStats()}`);
  click(".pvctl .vseg button", "나란히");
  await sleep(1500);
  log(`나란히 · ${canvasStats()}`);
  click(".pvctl .vseg button", "반반");
  await sleep(300);
  log(`보는 법: ${document.querySelector(".pvctl .vseg button.on")?.textContent}`);
  n = regionLog.length;
  const c1 = get();
  c1.setView({ z: 4, cx: c1.info!.width / 2, cy: c1.info!.height * 0.3 });
  await nextResult("4배 확대", n);
  // 옮기기: 옆으로 = 바닥 그림이 바로(검정 없음) → 되돌아옴 = 기억한 조각(다시 안 받음)
  const away = { z: 4, cx: c1.info!.width * 0.75, cy: c1.info!.height * 0.3 };
  n = regionLog.length;
  c1.setView(away);
  await sleep(50);
  log(`옆으로 옮김 바로 · ${canvasStats()}`);
  await nextResult("옆으로 옮김", n);
  n = regionLog.length;
  c1.setView({ z: 4, cx: c1.info!.width / 2, cy: c1.info!.height * 0.3 });
  await sleep(500);
  log(`되돌아옴 0.5초 · 새로 받음 ${regionLog.length - n}번 · 계산 중 ${!!document.querySelector(".page.on .busy")} · ${canvasStats()}`);
  if (get().flk!.fast > 1) {
    n = regionLog.length;
    get().setFullRes(true);
    await nextResult("원래 크기로 보기(4배 확대)", n, 300000);
    n = regionLog.length;
    get().setFullRes(false);
    await nextResult("다시 빠르게(1/" + get().flk!.fast + ")", n, 120000);
  }
  n = regionLog.length;
  c1.setView({ z: 1, cx: c1.info!.width / 2, cy: c1.info!.height / 2 });
  get().setT(Math.min(get().info!.frames - 1, get().t + 10));
  await nextResult("10장 뒤로(끝 장까지)", n, 120000);
  n = regionLog.length;
  get().setT(Math.max(0, get().t - 1));
  await nextResult("한 장 앞으로", n, 120000);
}

/** 준비 탭: 겹쳐 보기 + 하늘 본 고치기(붓·되돌리기·다시 칠하기) */
async function prepPhase(get: Get) {
  let n: number;
  get().setTab("prep");
  await sleep(2500);
  log(`준비 탭 · ${canvasStats()} · 그래프 ${document.querySelectorAll(".page.on .graph polyline").length}선`);
  click(".page.on .seg button", "깜빡임 칸");
  await sleep(1500);
  log(`깜빡임 칸 겹쳐 보기 · ${canvasStats()}`);
  if (get().flk!.has_sky) {
    // 하늘 본 고치기: 붓(뒤쪽 칠하기) → 되돌리기·다시 하기 → 이 장 보고 다시 칠하기(단추) → 처음 자동 칠로 → 다시 붓(작업에 고친 본이 붙나)
    click(".page.on .seg button", "하늘 지도");
    await sleep(1500);
    const { width: w, height: h } = get().info!;
    const rev = () => get().skyRev;
    let r0 = rev(),
      t1 = Date.now();
    log(`하늘 본 처음 · ${skyShare()}`);
    await skyPaint([[w / 2, 0, h / 2, 0]]);
    get().skyChanged(true);
    await sleep(1500);
    log(`땅 붓(위 가운데 반지름 ${Math.round(h / 2)}) ${Date.now() - t1}ms · ${skyShare()} · 고침 ${get().skyEdited}`);
    t1 = Date.now();
    const hu = await skyUndo(false),
      hr = await skyUndo(true);
    get().skyChanged(hr.edited);
    await sleep(1500);
    log(`되돌리기 → 고침 ${hu.edited}(남은 ${hu.undo}) · 다시 하기 → 고침 ${hr.edited}(남은 ${hr.undo}) ${Date.now() - t1}ms`);
    r0 = rev();
    t1 = Date.now();
    click(".page.on button", "자동으로 칠하기");
    await until(() => rev() > r0, 120000, "이 장 보고 다시 칠하기");
    await sleep(1000);
    log(`이 장 보고 다시 칠하기 ${((Date.now() - t1) / 1000).toFixed(1)}초 · ${skyShare()} · 고침 ${get().skyEdited}`);
    r0 = rev();
    t1 = Date.now();
    get().skyChanged((await skyFind(null)).edited); // 처음 자동 칠로(단추 없음, 뒤쪽 그대로)
    await until(() => rev() > r0 && !get().skyEdited, 120000, "처음 자동 칠로");
    await sleep(1000);
    log(`처음 자동 칠로 ${((Date.now() - t1) / 1000).toFixed(1)}초 · ${skyShare()}`);
    await skyPaint([[w / 2, h, h / 8, 1]]);
    get().skyChanged(true);
    n = regionLog.length;
    get().setTab("adj");
    await nextResult("하늘 본 고친 뒤 결과", n, 300000);
  } else get().setTab("adj");
}

/** 작업 하나 넣고 끝날 때까지 기다림(끝난 작업을 돌려줌) */
async function runJob(get: Get, S: Ctx["A"], extra: Partial<Job>, out: Parameters<Ctx["addJob"]>[2], k: string) {
  const before = get().jobs.length;
  await get().addJob(S, extra, out);
  await until(() => get().jobs.length > before, 5000, `작업 들어감 ${k}`);
  const id = get().jobs[get().jobs.length - 1].id;
  const job = () => get().jobs.find(j => j.id === id) as Job;
  await until(() => job().state === "done" || job().state === "failed", 900000, `작업 ${k} 끝`);
  return job();
}

/** 작업 줄: 넣기 → 진행 → 멈춤 → 이어하기 → 끝 */
async function jobPhase(get: Get) {
  const before = get().jobs.length;
  await get().addJob(get().A, { summary: "자동 시험" });
  await until(() => get().jobs.length > before, 5000, "작업 들어감");
  const id = get().jobs[get().jobs.length - 1].id;
  const job = () => get().jobs.find(j => j.id === id) as Job;
  await until(() => job().state === "run" || job().state === "done", 30000, "작업 시작");
  await until(() => Number(job().progress.done ?? 0) >= 3 || job().state !== "run", 300000, "장 3개");
  log(`작업 진행: ${JSON.stringify(job().progress)} · 훑어 둔 밝기 ${job().lumas ? "씀" : "안 씀"} · 고친 하늘 본 ${job().sky ? "붙음" : "없음"}`);
  await invoke("job_act", { id, act: "stop" });
  await until(() => job().state !== "run", 60000, "멈춤");
  log(`멈춤 뒤: ${job().state} ${job().message}`);
  await invoke("job_act", { id, act: "resume" });
  await until(() => job().state === "done" || job().state === "failed", 900000, "작업 끝");
  log(`작업 끝: ${job().state} ${job().message} 출력 ${job().output} 마지막 진행 ${JSON.stringify(job().progress)}`);
}

/** 구간 시험 → 앱 안 반복 재생, 속도 재기, 환경설정 장치 찾기, 색 테마 */
async function testPhase(get: Get) {
  click(".tlh .btn", "이 구간 시험");
  await until(() => !!document.querySelector<HTMLVideoElement>(".testpv video")?.videoWidth, 600000, "구간 시험 영상");
  const v = document.querySelector<HTMLVideoElement>(".testpv video")!;
  log(`구간 시험 재생: ${v.videoWidth}×${v.videoHeight} ${v.duration.toFixed(2)}초 재생 중 ${!v.paused}`);
  click(".tlh .btn", "속도 재기");
  await until(() => /장당/.test(document.querySelector(".page.on .stat")?.textContent ?? ""), 600000, "속도 재기");
  log(`속도 재기: ${document.querySelector(".page.on .stat")!.textContent}`);
  get().setTab("set");
  await sleep(500);
  click(".page.on .setnav button", "계산 장치");
  await sleep(500);
  click(".page.on .btn", "시험 시작");
  await until(() => !!document.querySelector(".page.on .sbar.best"), 600000, "장치 찾기");
  log(`장치 찾기: ${[...document.querySelectorAll(".page.on .sbar")].map(e => e.textContent).join(" / ")}`);
  // 색 테마: 기본 = 기존 남색, 새것 = 회색
  const bg = () => getComputedStyle(document.body).backgroundColor;
  const th0 = `${get().prefs.theme} ${bg()}`;
  get().setPrefs({ theme: "new" });
  await sleep(300);
  log(`색 테마: ${th0} → ${get().prefs.theme} ${bg()}`);
  get().setPrefs({ theme: "old" });
}

/** 노이즈 손으로 재기 + 별 궤적 + 저장 형식 여러 가지(짧은 구간 작업) */
async function morePhase(get: Get) {
  // 노이즈 손으로 재기(하늘 네모) + 별 궤적 + HEVC(영상) / 영상도 저장(사진) — 짧은 구간 작업 하나로
  get().setTab("prep");
  await sleep(1500);
  const { measureBoxes } = await import("./NoiseCard");
  const inf = get().info!;
  const prof = await measureBoxes(get(), [{ x: (inf.width * 0.4) | 0, y: (inf.height * 0.08) | 0, w: 256, h: 256 }]);
  await sleep(500);
  log(
    `노이즈 손으로 재기: ${get().noise.mode} · 자동 첫 값 ${prof?.auto[26]?.toExponential(2)} → 손 ${prof?.box?.[26]?.toExponential(2)} · 막대 ${document.querySelectorAll(".page.on .nbars rect").length}개`,
  );
  get().setPrefs({ trails: "all" });
  await sleep(300);
  const isVideo = inf.kind === "video";
  // 저장 형식은 저장 탭처럼 통째로 줌(한 칸만 덮으면 기본 형식의 프로파일 등이 남아 엇갈림)
  const j2 = await runJob(
    get,
    get().A,
    { start: 0, count: Math.min(20, inf.frames), summary: "자동 시험(손 노이즈·궤적·영상)" },
    isVideo ? { ...OUT_DEF.video, vfmt: "hevc", vbits: 10 } : { ...OUT_DEF.photo, out: "both" },
    "2",
  );
  const p2 = j2.progress as Record<string, unknown>;
  log(
    `작업 2: ${j2.state} ${j2.message} · 요약 "${j2.summary}" · 출력 ${j2.output} · 영상 ${p2.video ?? "-"} · 궤적 ${p2.trails ?? "-"} / 한 장 ${p2.trails_still} · noise ${j2.noise ? "있음" : "없음"}`,
  );
  get().setPrefs({ trails: null });
  await invoke("noise_fix", { data: null });

  // 2차 기능: 영상 = 낱장 PNG + 깜빡임 한 번 더 / 사진 = 색·밝기·비트 직접(P3·일반·8비트 TIFF)
  const j3 = await runJob(
    get,
    { ...get().A, flicker_again: true },
    isVideo
      ? { start: 0, count: Math.min(6, inf.frames), summary: "자동 시험(낱장 PNG·깜빡임 한 번 더)" }
      : { start: 0, count: Math.min(5, inf.frames), summary: "자동 시험(P3 일반 8비트 TIFF)" },
    isVideo ? { ...OUT_DEF.video, out: "frames", pfmt: "png" } : { ...OUT_DEF.photo, pfmt: "tiff", pcol: "p3", ptone: "sdr", pbits: 8 },
    "3",
  );
  log(`작업 3: ${j3.state} ${j3.message} · 요약 "${j3.summary}" · 출력 ${j3.output}`);
  if (!isVideo) {
    // 저장 기본값: 사진 묶음 기본 = 영상만 HEVC → 기본값 그대로 작업 넣기(사진 없이 영상 하나)
    const od = get().prefs.outDef;
    get().setPrefs({ outDef: { ...od, photo: { ...od.photo, out: "video", vfmt: "hevc" } } });
    await sleep(300);
    const j4 = await runJob(get, get().A, { start: 0, count: Math.min(5, inf.frames), summary: "자동 시험(영상만)" }, undefined, "4");
    log(`작업 4: ${j4.state} ${j4.message} · 요약 "${j4.summary}" · 출력 ${j4.output} · 영상만 ${j4.video_only} · 형식 ${j4.video}`);
    get().setPrefs({ outDef: od });
  }
}

export async function runAuto(get: Get, target: string, out: string | null) {
  try {
    log(`시작: ${target} · 그림 길 ${await transportKind()}`);
    if (out) get().setPrefs({ outDir: { ...get().prefs.outDir, [target]: out } });
    get().replaceA({}); // 앞 시험이 남긴 지난 설정 말고 기본값에서
    const t0 = Date.now();
    await openPhase(get, target, t0);
    await previewPhase(get, t0);
    await viewPhase(get);
    await prepPhase(get);
    await jobPhase(get);
    await testPhase(get);
    await morePhase(get);
    log(
      `작업 줄 폴더: ${get()
        .jobs.map(j => `${j.kind ?? "완성"}:${j.state}:${j.out.split("/").slice(-1)[0]}`)
        .join(", ")}`,
    );
    log(`전체 ${((Date.now() - t0) / 1000).toFixed(0)}초`);
  } catch (e) {
    log("실패: " + String(e));
  }
  log("END");
}
