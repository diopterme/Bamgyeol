// 3 섞기·미리보기: 미리보기 + 장면 줄 + 손잡이 칸. 맨 위 정렬은 고른 이름 한 줄만(바꾸는 곳은 2 정렬 탭).
// 보는 법·확대는 그림 오른쪽 아래, 원본은 그림을 누르고 있는 동안(겹쳐 보기는 2 정렬 탭에)
import { memo, useEffect, useMemo, useState } from "react";
import { REMOTE, fileUrl, type FlickerData, type Info as SrcInfo, type Job } from "../api";
import type { Ctx } from "../App";
import { Icon, type IconName } from "../icons";
import { Info, KnobPanel, TrailKnobs } from "../Knobs";
import { TOOL_HELP } from "../helpknobs";
import { ALIGN_NAME, GROUPS, forPreview, summary, val } from "../knobdefs";
import { TRAILS_ON } from "../prefs";
import { Preview, ZOOM_HOW, type Panes } from "../Preview";
import { ZMAX } from "../usePanZoom";
import { ScanAll, Timeline } from "../Timeline";
import { gpuDevice, hdrScreen } from "../hdr";
import { dur, middle, useDismiss } from "../util";

type Cmp = "split" | "side" | "single" | "diff";
const CMPS: [Cmp, string, IconName][] = [
  ["split", "반반", "split"],
  ["side", "나란히", "side"],
  ["single", "한 장", "single"],
  ["diff", "지운 것", "removed"],
];
const ZOOMS = [1, 2, 4, 8, 16, 32];
const Tip = ({ id }: { id: keyof typeof TOOL_HELP }) => {
  const h = TOOL_HELP[id];
  return (
    <Info title={h.title} pic={h.pic}>
      {h.text}
    </Info>
  );
};
const RLEN = 50; // 시험 구간 장 수

/** 장면 줄 아래 한 줄: 구간 시험·속도 재기 진행과 결과 */
function statLine(test: Job | undefined, speed: Job | undefined, n: number): React.ReactNode {
  const run = (j: Job, what: string) => {
    const p = j.progress as Record<string, number>;
    if (j.state === "wait") return `${what} 차례를 기다리는 중이에요. 작업 줄에서 돌던 것이 끝나면 시작해요`;
    if (j.state === "failed") return `${what} 실패: ${j.message}`;
    if (j.state === "paused") return `${what} 멈춤`;
    return `${what} 중… ${j.message || (p.total ? `${p.done ?? 0}/${p.total}장` : "")}`;
  };
  if (speed && speed.state !== "done") return run(speed, "속도 재기");
  if (test && test.state !== "done") return run(test, "구간 시험");
  if (speed?.state === "done") {
    const spf = Number(speed.progress.steady_sec_per_frame ?? speed.progress.sec_per_frame);
    const used = String(speed.progress.used ?? "").toUpperCase();
    return (
      <>
        가운데 {speed.count}장을 재 보니 장당 {spf.toFixed(2)}초예요. {n}장 전체는 약 <b>{dur(spf * n)}</b> 걸려요. 지금 설정으로{used ? ` ${used}에서` : ""} 잰
        값이고, 앞뒤 훑기와 이어 붙이기 시간은 빠져 있어요.
      </>
    );
  }
  return "";
}

/** HDR로 보기: HDR 영상 + HDR 화면이면 자동 켬, 아니면 회색 + 이유. 모니터를 옮기면 다시 판단 */
function useHdrView(info: SrcInfo | null) {
  const [screenHdr, setScreenHdr] = useState(hdrScreen);
  const [gpuOk, setGpuOk] = useState(false);
  const [hdrUser, setHdrUser] = useState<boolean | null>(null);
  useEffect(() => {
    gpuDevice().then(d => setGpuOk(!!d));
    const mq = matchMedia("(dynamic-range: high)");
    const f = () => setScreenHdr(mq.matches);
    mq.addEventListener("change", f);
    return () => mq.removeEventListener("change", f);
  }, []);
  useEffect(() => setHdrUser(null), [info?.path]);
  const srcHdr = !!info && (info.transfer === "pq" || info.transfer === "hlg");
  const why = !srcHdr
    ? "원본이 일반 밝기 영상이에요"
    : !screenHdr
      ? "지금 화면이 HDR 을 못 보여 줘요. 모니터의 HDR 설정을 확인하세요"
      : !gpuOk && !REMOTE
        ? "그래픽 기능(WebGPU)이 없어요"
        : "";
  return { srcHdr, why, on: !why && (hdrUser ?? true), setUser: setHdrUser };
}
type HdrView = ReturnType<typeof useHdrView>;

/** 확대: 작게 · 화면 맞춤(지금 배율) · 크게 */
function ZoomButtons({ c }: { c: Ctx }) {
  const info = c.info!;
  const zi = ZOOMS.findIndex(z => z >= c.view.z - 1e-6);
  const setZ = (z: number) => c.setView({ ...c.view, z: Math.max(1, Math.min(ZMAX, z)) });
  return (
    <div className="zm">
      <button onClick={() => setZ(ZOOMS[Math.max(0, (zi < 0 ? ZOOMS.length : zi) - 1)])} title="작게">
        −
      </button>
      <button className="zv" onClick={() => c.setView({ z: 1, cx: info.width / 2, cy: info.height / 2 })} title="화면 맞춤">
        {c.view.z <= 1.001 ? "맞춤" : `${c.view.z < 10 ? c.view.z.toFixed(c.view.z % 1 ? 1 : 0) : Math.round(c.view.z)}배`}
      </button>
      <button onClick={() => setZ(ZOOMS.find(z => z > c.view.z + 1e-6) ?? ZMAX)} title="크게">
        +
      </button>
    </div>
  );
}

/** HDR 로 보기 · 원래 크기 단추(해당될 때만) */
function ModeChips({ c, flk, hv }: { c: Ctx; flk: FlickerData; hv: HdrView }) {
  return (
    <>
      {hv.srcHdr && (
        <>
          <button
            className={"pvchip" + (hv.on ? " on" : "")}
            disabled={!!hv.why}
            title={hv.why ? "켤 수 없어요. " + hv.why : "HDR 영상을 HDR 화면에서 보고 있어서 자동으로 켰어요"}
            onClick={() => hv.setUser(!hv.on)}
          >
            HDR
          </button>
          <Tip id="hdr" />
        </>
      )}
      {flk.fast > 1 && (
        <>
          <button
            className={"pvchip" + (c.fullRes ? " on" : "")}
            onClick={() => c.setFullRes(!c.fullRes)}
            title={c.fullRes ? "원래 크기로 계산 중" : `빠르게 보려고 1/${flk.fast} 크기로 계산 중. 누르면 원래 크기로`}
          >
            원래 크기
          </button>
          <Tip id="full" />
        </>
      )}
    </>
  );
}

/** 그림 오른쪽 아래: 보는 법 · 확대 · HDR · 원래 크기 */
function PreviewTools({ c, flk, cmp, setCmp, hv }: { c: Ctx; flk: FlickerData; cmp: Cmp; setCmp: (m: Cmp) => void; hv: HdrView }) {
  return (
    <div className="pvctl">
      <div className="vseg">
        {CMPS.map(([id, n, ic]) => (
          <button key={id} className={cmp === id ? "on" : ""} title={n} onClick={() => setCmp(id)}>
            <Icon name={ic} />
            <span>{n}</span>
          </button>
        ))}
      </div>
      <Tip id="view" />
      <ZoomButtons c={c} />
      <ModeChips c={c} flk={flk} hv={hv} />
    </div>
  );
}

/** 구간 시험 결과: 앱 안에서 반복 재생(결과 / 원본) */
function TestPlayer({ ts }: { ts: Tests }) {
  const { testUrl: url, showBefore, setShowBefore } = ts;
  if (!url) return null;
  return (
    <div className="testpv">
      <div className="bar">
        <b>▶ 구간 시험 {ts.testJob?.trails ? "별 궤적" : "결과"} 반복 재생</b>
        <span className="sub">
          ({ts.rangeStart + 1}~{ts.rangeStart + RLEN}번, 일반 밝기 미리보기 영상)
        </span>
        <span className="sp" />
        <div className="seg">
          <button className={showBefore ? "" : "on"} onClick={() => setShowBefore(false)}>
            결과
          </button>
          <button className={showBefore ? "on" : ""} onClick={() => setShowBefore(true)}>
            원본
          </button>
        </div>
        <button className="btn sm" onClick={() => ts.setTestUrl(null)}>
          닫기
        </button>
      </div>
      <video key={showBefore ? "b" : "a"} src={showBefore ? url.before : url.after} autoPlay loop muted playsInline />
    </div>
  );
}

/** 구간 시험(장면 줄 위 노란 구간 50장 → 앱 안 반복 재생) · 속도 재기(가운데 12장) */
function useTests(c: Ctx) {
  const { info, toast } = c;
  const [rangeStart, setRangeStart] = useState(0);
  const [testId, setTestId] = useState<number | null>(null);
  const [speedId, setSpeedId] = useState<number | null>(null);
  const [testUrl, setTestUrl] = useState<{ after: string; before: string } | null>(null);
  const [showBefore, setShowBefore] = useState(false);
  useEffect(() => {
    setRangeStart(Math.max(0, Math.min((info?.frames ?? 0) - RLEN, c.t - RLEN / 2)));
    setTestId(null);
    setSpeedId(null);
    setTestUrl(null);
  }, [info?.path]); // eslint-disable-line react-hooks/exhaustive-deps -- 새 원본을 열 때만 그때 보는 장 둘레로(장을 옮길 때마다 구간이 따라가지 않게)
  const testJob = c.jobs.find(j => j.id === testId);
  const speedJob = c.jobs.find(j => j.id === speedId);
  const testState = testJob?.state;
  const testProg = testJob?.progress as Record<string, string> | undefined;
  useEffect(() => {
    if (testState !== "done" || !testProg) return;
    Promise.all([fileUrl(testProg.trails_sdr || testProg.after), fileUrl(testProg.before)])
      .then(([after, before]) => setTestUrl({ after, before }))
      .catch(e => toast(String(e)));
  }, [testState]); // eslint-disable-line react-hooks/exhaustive-deps -- 끝난 때 한 번만(진행 소식마다 progress 가 새 객체)
  return { rangeStart, setRangeStart, testJob, speedJob, setTestId, setSpeedId, testUrl, setTestUrl, showBefore, setShowBefore };
}
type Tests = ReturnType<typeof useTests>;

/** 장면 줄 머리: 지금 장 + 이 구간 시험 · 속도 재기 · 작업 줄에 넣기 */
function TestBar({ c, ts }: { c: Ctx; ts: Tests }) {
  const { A, D } = c;
  const info = c.info!;
  const { rangeStart, testJob, speedJob } = ts;
  return (
    <div className="tlh">
      <b>
        {c.t + 1} / {info.frames}번 장
      </b>
      <Tip id="timeline" />
      <span className="sp" />
      <button
        className="btn"
        disabled={testJob?.state === "run" || testJob?.state === "wait"}
        onClick={async () => {
          ts.setTestUrl(null);
          ts.setTestId(
            await c.addJob(A, {
              kind: "test",
              start: rangeStart,
              count: Math.min(RLEN, info.frames),
              summary: `구간 ${rangeStart + 1}~${rangeStart + RLEN}번 · ${summary(A, D)}`,
            }),
          );
        }}
      >
        <Icon name="play" />이 구간 시험 <span className="cnt">{Math.min(RLEN, info.frames)}장</span>
      </button>
      <button
        className="btn"
        disabled={speedJob?.state === "run" || speedJob?.state === "wait"}
        onClick={async () => {
          const { start, count } = middle(info.frames);
          ts.setSpeedId(await c.addJob(A, { kind: "speed", start, count, summary: `속도 재기 · 가운데 ${count}장 · ${summary(A, D)}` }));
        }}
      >
        <Icon name="timer" />
        속도 재기
      </button>
      <button className="btn go" onClick={() => c.addJob(A, { summary: summary(A, D) })}>
        <Icon name="send" />
        작업 줄에 넣기
      </button>
    </div>
  );
}

type Preset = Ctx["prefs"]["presets"][number];

/** 내 설정: 새로 저장(이름 묻기) · 전부 기본값 · 불러오기 · 지우기 */
function presetActions({ prefs, setPrefs, toast, A, replaceA }: Ctx) {
  return {
    save: () => {
      const name = window.prompt("이 설정의 이름", `내 설정 ${prefs.presets.length + 1}`);
      if (name) {
        setPrefs({ presets: [...prefs.presets.filter(p => p.name !== name), { name, settings: A }] });
        toast(`'${name}' 저장했어요`);
      }
    },
    reset: () => {
      replaceA({});
      toast("전부 기본값으로 되돌렸어요");
    },
    load: (p: Preset) => {
      replaceA(p.settings);
      toast(`'${p.name}' 불러왔어요`);
    },
    remove: (p: Preset) => setPrefs({ presets: prefs.presets.filter(q => q.name !== p.name) }),
  };
}

/** 손잡이 칸 머리의 "내 설정" 메뉴: 새로 저장 · 전부 기본값 · 불러오기 · 지우기 */
function PresetMenu({ c }: { c: Ctx }) {
  const [open, setOpen] = useState(false);
  const { presets } = c.prefs;
  const act = presetActions(c);
  const box = useDismiss(open, () => setOpen(false));
  const pick = (f: () => void) => () => {
    f();
    setOpen(false);
  };
  return (
    <div className="menu" ref={box}>
      <button className="btn sm" onClick={() => setOpen(!open)}>
        <Icon name="mine" />내 설정 ▾
      </button>
      {open && (
        <div className="dd right" onMouseLeave={() => setOpen(false)}>
          <button onClick={pick(act.save)}>새로 저장…</button>
          <button onClick={pick(act.reset)}>전부 기본값</button>
          {presets.length > 0 && <div className="sep" />}
          {presets.map(p => (
            <button key={p.name} onClick={pick(() => act.load(p))}>
              불러오기: {p.name}
            </button>
          ))}
          {presets.length > 0 && <div className="sep" />}
          {presets.map(p => (
            <button key={"x" + p.name} onClick={pick(() => act.remove(p))}>
              지우기: {p.name}
            </button>
          ))}
        </div>
      )}
    </div>
  );
}

/** 오른쪽 손잡이 칸(접으면 좁은 띠) */
function KnobSide({ c, fold, setFold }: { c: Ctx; fold: boolean; setFold: (f: boolean) => void }) {
  const { A, D } = c;
  const anyOpen = GROUPS.slice(1).some(g => c.prefs.drawers[g] ?? true);
  return (
    <div className={"kp" + (fold ? " fold" : "")}>
      <div className="kph">
        <b>손잡이</b>
        <span className="sp" />
        <PresetMenu c={c} />
        <button className="btn sm" onClick={() => c.setPrefs({ drawers: Object.fromEntries(GROUPS.slice(1).map(g => [g, !anyOpen])) })}>
          {anyOpen ? "모두 접기" : "모두 펴기"}
        </button>
        <button className="btn sm foldb" title={fold ? "펼치기" : "접기"} onClick={() => setFold(!fold)}>
          {fold ? "‹" : "›"}
        </button>
      </div>
      <div className="kb">
        <KnobPanel
          S={A}
          D={D}
          set={c.setA}
          lumaAuto={c.lumaAuto}
          open={c.prefs.drawers}
          setOpen={o => c.setPrefs({ drawers: o })}
          top={
            <div className="dw pin">
              <div className="dwh">
                <b>정렬</b>
                <span className="sum">{ALIGN_NAME[val(A, D, "align") as string]}</span>
              </div>
            </div>
          }
          make={
            TRAILS_ON && (
              <TrailKnobs
                trails={c.prefs.trails}
                trailN={c.prefs.trailN}
                set={(t, n) => c.setPrefs({ trails: t, ...(n ? { trailN: n } : {}) })}
                photo={c.info?.kind !== "video"}
                gap={c.prefs.trailsGap}
                setGap={v => c.setPrefs({ trailsGap: v })}
              />
            )
          }
        />
      </div>
    </div>
  );
}

/** 스페이스 = 누르는 동안 원본, ← → = 한 장씩(글 쓰는 칸 밖에서, 이 탭이 보일 때만) */
function useAdjKeys(on: boolean, t: number, setT: (t: number) => void, frames: number, setHold: (h: boolean) => void) {
  useEffect(() => {
    if (!on) return;
    const typing = (e: KeyboardEvent) => (e.target as HTMLElement).closest?.("input, textarea");
    const down = (e: KeyboardEvent) => {
      if (typing(e)) return;
      if (e.code === "Space") {
        e.preventDefault();
        setHold(true);
      }
      if (e.code === "ArrowLeft") setT(Math.max(0, t - 1));
      if (e.code === "ArrowRight") setT(Math.min(frames - 1, t + 1));
    };
    const up = (e: KeyboardEvent) => {
      if (e.code === "Space") setHold(false);
    };
    window.addEventListener("keydown", down);
    window.addEventListener("keyup", up);
    return () => {
      window.removeEventListener("keydown", down);
      window.removeEventListener("keyup", up);
    };
  }, [on, t, setT, frames, setHold]);
}

/** 보는 법 → 칸 나누기 */
function panesOf(holdO: boolean, cmp: Cmp): Panes {
  if (holdO) return { kind: "single", left: "orig", labels: ["원본 (누르는 동안)"] };
  if (cmp === "split" || cmp === "side") return { kind: cmp, left: "orig", right: "A", labels: ["원본", "결과"] };
  if (cmp === "single") return { kind: "single", left: "A", labels: ["결과"] };
  return { kind: "diff", left: "A", labels: ["지운 것만 (4배 강조). 별이나 불빛 모양이 보이면 너무 많이 지운 거예요"] };
}

/** 그림 가운데 알림 한 줄(궤적 · 손으로 잰 노이즈는 원래 크기에서만 · HDR 을 일반으로 보는 중) */
function adjNote(c: Ctx, flk: FlickerData, hv: HdrView) {
  if (c.prefs.trails !== null) return "별 궤적은 여러 장을 쌓아 만들어요. 여기에는 노이즈를 지운 장이 보이고, 궤적은 '이 구간 시험'으로 볼 수 있어요";
  if (flk.fast > 1 && !c.fullRes && c.noise.mode === "manual")
    return "손으로 잰 노이즈는 '원래 크기로 보기'를 켜야 써요. 줄인 그림은 노이즈 크기가 달라서 자동으로 재요";
  if (hv.srcHdr && !hv.on) return "일반 밝기로 바꿔 보는 중이에요. 저장은 HDR 그대로 해요";
  return undefined;
}

/** 처음 쓰는 사람 안내(한 번 끌거나 누르면 사라짐) */
function adjHint(shown: boolean, kind: Panes["kind"]) {
  if (!shown) return undefined;
  return kind === "split" ? `그림을 누르고 있으면 원본이 보여요. 가운데 선을 끌어 비교하고, ${ZOOM_HOW} 확대돼요` : "그림을 누르고 있으면 원본이 보여요";
}

/** 그림 아래: 장면 줄 머리 · 깜빡임 재기 · 장면 줄 · 시험 결과 한 줄 */
function TimelineArea({ c, flk, ts }: { c: Ctx; flk: FlickerData; ts: Tests }) {
  const info = c.info!;
  const { A, D } = c;
  return (
    <div className="tl">
      <TestBar c={c} ts={ts} />
      <ScanAll c={c} />
      <Timeline
        n={info.frames}
        t={c.t}
        setT={c.setT}
        th={c.th}
        flk={flk}
        win={val(A, D, "window") as number}
        chroma={val(A, D, "chroma_window") as number}
        range={[ts.rangeStart, Math.min(RLEN, info.frames)]}
        setRange={ts.setRangeStart}
      />
      <div className="stat">{statLine(ts.testJob, ts.speedJob, info.frames)}</div>
    </div>
  );
}

export const AdjustTab = memo(function AdjustTab({ c }: { c: Ctx }) {
  const { info, flk, A } = c;
  const [cmp, setCmp] = useState<Cmp>("split");
  const [holdO, setHoldO] = useState(false);
  const [fold, setFold] = useState(false);
  const [dragged, setDragged] = useState(false);
  const hv = useHdrView(info);
  const ts = useTests(c);
  const on = c.tab === "adj";
  useAdjKeys(on, c.t, c.setT, info?.frames ?? 1, setHoldO);
  const pa = useMemo(() => forPreview(A), [A]);
  if (!info || !flk) return null;
  const panes = panesOf(holdO, cmp);

  return (
    <section className={"page" + (on ? " on" : "") + (fold ? " fold" : "")} id="p-adj">
      <div className="adjL">
        <div className="pvarea">
          <Preview
            iw={info.width}
            ih={info.height}
            t={c.t}
            panes={panes}
            A={pa}
            full={c.fullRes && flk.fast > 1}
            rev={(flk.full ? 1 : 0) + 2 * c.skyRev}
            view={c.view}
            setView={c.setView}
            split={c.split}
            setSplit={p => {
              c.setSplit(p);
              setDragged(true);
            }}
            onHold={d => {
              setHoldO(d);
              if (d) setDragged(true);
            }}
            hint={adjHint(!dragged && !holdO, panes.kind)}
            hdr={hv.on}
            note={adjNote(c, flk, hv)}
          />
          {!ts.testUrl && <PreviewTools c={c} flk={flk} cmp={cmp} setCmp={setCmp} hv={hv} />}
          <TestPlayer ts={ts} />
        </div>
        <TimelineArea c={c} flk={flk} ts={ts} />
      </div>
      <KnobSide c={c} fold={fold} setFold={setFold} />
    </section>
  );
});
