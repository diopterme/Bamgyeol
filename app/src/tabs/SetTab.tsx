// 환경설정: 왼쪽 목록 + 오른쪽 내용(설명은 한 줄 + ⓘ). 저장 기본값 · 계산 장치 · 메모리 막대 하나 + 한도 손잡이(동시 조각 수·띠 크기·동시 처리 수는 세부 더 보기) · 화면
import { memo, useState } from "react";
import type { Ctx } from "../App";
import { openLink, pick } from "../api";
import { Bar, Seg, useInfo } from "../Knobs";
import { K, val } from "../knobdefs";
import { OUT_DEF, type Out } from "../outdef";
import { OUT_INFO, OutPick } from "./SaveTab";
import { SPEED_N, middle } from "../util";
import { version } from "../../src-tauri/tauri.conf.json";
import { KO, t } from "../i18n";

const SECS = [t("저장 기본값", "Save defaults"), t("계산 장치", "Compute device"), t("메모리", "Memory"), t("화면", "Appearance"), t("정보", "About")];
const REPO = "https://github.com/diopterme/bamgyeol";
const DEV_ITEMS = K.device.o as [string, string][];
const DEVS = DEV_ITEMS.slice(0, 2); // 장치 찾기는 GPU·CPU 만("둘 다"는 긴 작업에서만 차이)

const OUT_SET_INFO = (
  <>
    <div>
      {t(
        '저장 탭의 [바꾸기]는 그 작업만 바꿔요. 거기서 "이걸 기본값으로"를 누르면 그 값이 여기로 와요.',
        '[Change] on the Save tab changes only that job. Click "Make this the default" there to bring the value here.',
      )}
    </div>
    {OUT_INFO}
  </>
);
const DEV_INFO = (
  <div>
    {t(
      '"둘 다"는 조각 하나는 GPU 로, 하나는 CPU 로 동시에 계산해요. 메모리가 조각 둘을 담을 만큼 있어야 해요.',
      '"Both" computes one chunk on the GPU and another on the CPU at the same time. Memory must hold two chunks.',
    )}
  </div>
);
const SPEED_INFO = (
  <div>
    {t(
      '작업 줄에서 돌던 것이 끝난 다음에 재요. 숫자는 한 장에 걸린 초이고, 짧을수록 빨라요. "둘 다"는 긴 작업에서만 차이가 나서 짧은 시험으로는 못 재요.',
      'Runs after the current job in the queue finishes. The number is seconds per frame; shorter is faster. "Both" only helps on long jobs, so a short test can\'t measure it.',
    )}
  </div>
);
const MEM_INFO = (
  <>
    <div>
      {t(
        "한 조각이 안 들어가면 띠로 나눠 처리하고, 메모리가 남으면 조각을 여러 개 동시에 돌려요.",
        "If a chunk doesn't fit, it is processed in strips. If memory is left over, several chunks run at once.",
      )}
    </div>
    <div>
      {t(
        "4K 한 조각은 약 5GB, 8K 는 띠로 나눠 약 10GB 를 써요. 실제 계획은 작업을 시작할 때 작업 줄에 나와요.",
        "A 4K chunk uses about 5 GB, and 8K in strips about 10 GB. The actual plan appears in the queue when a job starts.",
      )}
    </div>
  </>
);

const STRIP: [string, number | null][] = [
  [t("8K 이상 (자동)", "8K and up (auto)"), null],
  [t("4K 이상", "4K and up"), 8],
  [t("늘 띠", "Always"), 0.01],
  [t("안 함", "Never"), 10000],
];

type Info = ReturnType<typeof useInfo>; // [ⓘ 단추, 설명 카드]

/** 저장할 곳: 원본 옆 / 정한 폴더 */
function DestPick({ c }: { c: Ctx }) {
  const { prefs, setPrefs } = c;
  const od = prefs.outDef;
  return (
    <>
      <div className="kg">{t("저장할 곳", "Destination")}</div>
      <div className="chg-panel">
        <span className="l">{t("자리", "Location")}</span>
        <Seg
          items={[
            [t("원본 옆", "Next to source"), false],
            [t("정한 폴더", "Chosen folder"), true],
          ]}
          value={!!od.dest}
          onChange={async v => {
            const d = v ? await pick(true) : null;
            if (!v || d) setPrefs({ outDef: { ...od, dest: d } });
          }}
        />
      </div>
      {od.dest && (
        <div className="autol" style={{ marginTop: 6 }}>
          <span>{od.dest}</span>
          <button
            className="btn sm"
            onClick={async () => {
              const d = await pick(true);
              if (d) setPrefs({ outDef: { ...od, dest: d } });
            }}
          >
            {t("폴더 바꾸기", "Change folder")}
          </button>
        </div>
      )}
    </>
  );
}

/** 저장 기본값: 영상·사진 묶음 따로 + 저장할 곳 */
function OutSection({ c, info: [outIb, outBox] }: { c: Ctx; info: Info }) {
  const { prefs, setPrefs } = c;
  const od = prefs.outDef;
  const setOd = (k: "video" | "photo", p: Partial<Out>) => setPrefs({ outDef: { ...od, [k]: { ...od[k], ...p } } });
  return (
    <div className="card">
      {/* 저장 탭처럼 설명 줄 없이 늘 펼침, 처음 값 단추는 제목 줄 오른쪽 */}
      <h4>
        {t("저장 기본값", "Save defaults")} {outIb}
        <button
          className="btn sm"
          style={{ marginLeft: "auto" }}
          disabled={JSON.stringify(od) === JSON.stringify(OUT_DEF)}
          title={t("영상 ProRes, 사진 묶음 원본과 같게, 원본 옆", "Video ProRes, photo sequence same as source, next to source")}
          onClick={() => setPrefs({ outDef: OUT_DEF })}
        >
          {t("↺ 처음 값으로", "↺ Reset")}
        </button>
      </h4>
      {outBox}
      <div className="kg">{t("영상을 열면", "When a video is opened")}</div>
      <OutPick o={od.video} set={p => setOd("video", p)} photo={false} detail />
      <div className="kg">{t("사진 묶음을 열면", "When a photo sequence is opened")}</div>
      <OutPick o={od.photo} set={p => setOd("photo", p)} photo detail />
      <DestPick c={c} />
    </div>
  );
}

/** 가장 빠른 장치 찾기: 가운데 몇 장을 장치마다 속도 재기 작업으로 */
function useDeviceTest(c: Ctx) {
  const [ids, setIds] = useState<Record<string, number | null>>({});
  const res = DEVS.map(([n, d]) => {
    const j = c.jobs.find(x => x.id === ids[d]);
    const spf = j?.state === "done" ? Number(j.progress.steady_sec_per_frame ?? j.progress.sec_per_frame) : null;
    return { n, d, j, spf };
  });
  const done = res.filter(r => r.spf !== null);
  const best = done.length === DEVS.length ? done.reduce((a, b) => (a.spf! <= b.spf! ? a : b)) : null;
  const maxS = Math.max(1, ...done.map(r => r.spf!));
  const testing = res.some(r => r.j && r.j.state !== "done" && r.j.state !== "failed");
  const startTest = async () => {
    if (!c.info) return;
    const { start, count } = middle(c.info.frames);
    const out: Record<string, number | null> = {};
    for (const [nm, d] of DEVS)
      out[d] = await c.addJob(
        { ...c.A, device: d },
        { kind: "speed", start, count, summary: t(`장치 찾기 · ${nm} · 가운데 ${count}장`, `Device test · ${nm} · middle ${count} frames`) },
      );
    setIds(out);
  };
  return { res, best, maxS, testing, startTest };
}

type DevTest = ReturnType<typeof useDeviceTest>;

/** 장치마다 잰 막대(짧을수록 빠름) + 시험 시작 + 가장 빠른 것으로 쓰기 */
function SpeedTest({ c, test }: { c: Ctx; test: DevTest }) {
  const { res, best, maxS, testing, startTest } = test;
  return (
    <>
      <div style={{ margin: "10px 0" }}>
        {res.map(r => (
          <div key={r.d} className={"sbar" + (best?.d === r.d ? " best" : "")}>
            <span>{r.n}</span>
            <div>
              <i style={{ width: r.spf ? (r.spf / maxS) * 100 + "%" : 0 }} />
            </div>
            <b>
              {r.spf
                ? r.spf.toFixed(2) + t("초", " s")
                : r.j
                  ? r.j.state === "failed"
                    ? t("실패", "Failed")
                    : r.j.state === "run"
                      ? t("재는 중", "Measuring")
                      : t("기다림", "Waiting")
                  : "—"}
            </b>
          </div>
        ))}
      </div>
      <div className="row">
        <button className="btn pri" disabled={!c.info || testing} onClick={startTest}>
          {c.info ? t("시험 시작", "Start test") : t("원본을 먼저 여세요", "Open a source first")}
        </button>
        {best && (
          <>
            <span>
              {t("가장 빠름:", "Fastest:")}{" "}
              <b className="ac">{t(`${best.n} (장당 ${best.spf!.toFixed(2)}초)`, `${best.n} (${best.spf!.toFixed(2)} s per frame)`)}</b>
            </span>
            <button
              className="btn sm"
              onClick={() => {
                c.setA("device", best.d);
                c.toast(t(`계산 장치를 ${best.n}로 바꿨어요`, `Compute device set to ${best.n}`));
              }}
            >
              {t("이걸로 쓰기", "Use this")}
            </button>
          </>
        )}
      </div>
    </>
  );
}

/** 이 컴퓨터: 코어 수 · GPU · 완성본 프로그램 */
function SysList({ sys }: { sys: Ctx["sys"] }) {
  return (
    <dl className="kv2" style={{ marginTop: 10 }}>
      <dt>CPU</dt>
      <dd>{t(`논리 코어 ${sys?.cpus ?? "?"}개`, `${sys?.cpus ?? "?"} logical cores`)}</dd>
      <dt>GPU</dt>
      <dd>{sys ? (sys.gpu ? t("있음", "Yes") : t("없음", "No")) : "?"}</dd>
      <dt>{t("완성본 프로그램", "Render program")}</dt>
      <dd className="small">
        {sys?.renderer_ok ? t("있음", "Found") : t("못 찾음", "Not found")}, {sys?.renderer}
      </dd>
    </dl>
  );
}

function DeviceSection({ c, test, info: [devIb, devBox], spdInfo: [spdIb, spdBox] }: { c: Ctx; test: DevTest; info: Info; spdInfo: Info }) {
  const { sys, A, D } = c;
  const dev = val(A, D, "device") as string;
  return (
    <div className="card">
      <h4>
        {t("계산 장치", "Compute device")} {devIb}
      </h4>
      {devBox}
      <Seg items={DEV_ITEMS} value={dev} onChange={v => c.setA("device", v)} />
      <div className="kl" style={{ marginTop: 6 }}>
        {sys && !sys.gpu
          ? t("쓸 수 있는 GPU 가 없어 CPU 로 계산해요.", "No usable GPU, so it computes on the CPU.")
          : dev === "gpu"
            ? t("그래픽카드로 계산해요. 가장 빨라요.", "Computes on the graphics card. Fastest.")
            : dev === "both"
              ? t("GPU 와 CPU 로 조각 둘을 동시에 계산해요.", "Computes two chunks at once, on the GPU and the CPU.")
              : t("CPU 로만 계산해요. GPU 보다 시간이 약 2배 걸려요.", "Computes on the CPU only. Takes about twice as long as the GPU.")}
      </div>
      <h4 style={{ marginTop: 16 }}>
        {t("가장 빠른 장치 찾기", "Find the fastest device")} {spdIb}
      </h4>
      {spdBox}
      <div className="kl">
        {t(
          `열린 원본 가운데 ${SPEED_N}장을 GPU 와 CPU 로 차례로 돌려 재요.`,
          `Runs the middle ${SPEED_N} frames of the open source on the GPU, then on the CPU.`,
        )}
      </div>
      <SpeedTest c={c} test={test} />
      <SysList sys={sys} />
    </div>
  );
}

/** 자동 단추 + 막대 한 줄(자동이면 막대는 흐림) */
function AutoBarRow({ name, auto, flip, bar }: { name: string; auto: boolean; flip: () => void; bar: React.ReactNode }) {
  return (
    <div className="kn">
      <div className="kh">
        <span className="kname">{name}</span>
        <button className={"chk" + (auto ? " on" : "")} onClick={flip}>
          {t("자동", "Auto")}
        </button>
      </div>
      <div className="kc">{bar}</div>
    </div>
  );
}

/** 메모리 세부: 동시 조각 수 · 띠 크기 · 동시 처리 수 */
function MemDetail({ c }: { c: Ctx }) {
  const { sys, prefs, setPrefs } = c;
  const { workers, threads } = prefs;
  return (
    <>
      <AutoBarRow
        name={t("동시 조각 수", "Chunks at once")}
        auto={workers === null}
        flip={() => setPrefs({ workers: workers === null ? 1 : null })}
        bar={
          <Bar
            min={1}
            max={4}
            st={1}
            value={workers ?? 1}
            disabled={workers === null}
            label={workers === null ? t("자동 (한도 안에 들어가는 만큼)", "Auto (as many as fit the limit)") : t(`${workers}개`, `${workers}`)}
            onChange={v => setPrefs({ workers: v })}
          />
        }
      />
      <div className="kn">
        <div className="kh">
          <span className="kname">{t("띠로 나눠 처리할 크기", "Use strips from")}</span>
        </div>
        <div className="kc">
          <Seg items={STRIP} value={prefs.stripFrom} onChange={v => setPrefs({ stripFrom: v })} />
        </div>
        <div className="kl">
          {t("메모리에 안 들어갈 때만 띠로 나누세요. 통째가 더 빨라요.", "Use strips only when frames don't fit in memory. Whole frames are faster.")}
        </div>
      </div>
      <AutoBarRow
        name={t("동시 처리 수", "Threads")}
        auto={threads === null}
        flip={() => setPrefs({ threads: threads === null ? (sys?.cpus ?? 8) : null })}
        bar={
          <Bar
            min={1}
            max={Math.max(2, sys?.cpus ?? 16)}
            st={1}
            value={threads ?? sys?.cpus ?? 8}
            disabled={threads === null}
            label={threads === null ? t("자동 (코어 수에 맞춤)", "Auto (matches core count)") : t(`${threads}개`, `${threads}`)}
            onChange={v => setPrefs({ threads: v })}
          />
        }
      />
    </>
  );
}

function MemSection({ c, more, setMore, info: [memIb, memBox] }: { c: Ctx; more: boolean; setMore: (m: boolean) => void; info: Info }) {
  const { sys, prefs, setPrefs } = c;
  const tot = sys?.memory_gb ?? 16;
  const lim = (tot * prefs.memPct) / 100;
  return (
    <div className="card">
      <h4>
        {t("메모리", "Memory")} {memIb}
      </h4>
      {memBox}
      <div className="kl">
        {t(`이 컴퓨터의 메모리 ${tot.toFixed(0)}GB 중 얼마까지 쓸지 정해요.`, `How much of this computer's ${tot.toFixed(0)} GB of memory to use.`)}
      </div>
      <div className="mem">
        <i style={{ width: prefs.memPct + "%", background: "var(--sub)", opacity: 0.55, borderRadius: "6px 0 0 6px" }} />
        <div className="lim" style={{ left: prefs.memPct + "%" }}>
          <b>{t(`한도 ${lim.toFixed(1)}GB`, `Limit ${lim.toFixed(1)} GB`)}</b>
        </div>
      </div>
      <div className="lg small">
        <span>
          <i style={{ background: "var(--sub)", height: 10 }} />
          {t("이 작업이 쓸 수 있는 곳", "Available to jobs")}
        </span>
        <span>
          <i style={{ background: "var(--line)", height: 10 }} />
          {t("다른 프로그램 몫", "Left for other programs")}
        </span>
      </div>
      <div className="kn" style={{ marginTop: 10 }}>
        <div className="kh">
          <span className="kname">{t("쓸 수 있는 한도", "Usage limit")}</span>
        </div>
        <div className="kc">
          <Bar min={30} max={95} st={5} value={prefs.memPct} label={`${prefs.memPct}% · ${lim.toFixed(1)}GB`} onChange={v => setPrefs({ memPct: v })} />
        </div>
      </div>
      <button className="mb" onClick={() => setMore(!more)}>
        {more ? "▾" : "▸"} {t("세부 3개 (동시 조각 수·띠 크기·동시 처리 수)", "3 details (chunks at once · strips · threads)")}
      </button>
      {more && <MemDetail c={c} />}
    </div>
  );
}

function ScreenSection({ c }: { c: Ctx }) {
  return (
    <div className="card">
      <h4>{t("색 테마", "Color theme")}</h4>
      <Seg<"old" | "new">
        items={[
          [t("기존 (남색·파랑)", "Classic (navy · blue)"), "old"],
          [t("새것 (회색·보라)", "New (gray · purple)"), "new"],
        ]}
        value={c.prefs.theme}
        onChange={v => c.setPrefs({ theme: v })}
      />
      <div className="kl" style={{ marginTop: 6 }}>
        {t("화면 색만 바뀌어요. 칸 배치와 글자 크기는 그대로예요.", "Only the colors change. Layout and text size stay the same.")}
      </div>
    </div>
  );
}

function Link({ url, children }: { url: string; children: string }) {
  return (
    <a
      href={url}
      target="_blank"
      rel="noopener"
      onClick={e => {
        e.preventDefault();
        void openLink(url);
      }}
    >
      {children}
    </a>
  );
}

// GPL 이 앱 안에서 보이라고 하는 것: 조건·보증 없음·원본 코드 위치(함께 넣은 FFmpeg 포함)
function AboutSection() {
  return (
    <div className="card">
      <h4>
        {t("밤결", "Bamgyeol")} {version}
      </h4>
      <div className="kl">
        {KO ? (
          <>
            <Link url={REPO}>소스 코드</Link> · GNU GPL v3 이상 조건의 자유 소프트웨어예요. 아무 보증 없이 나눠 줘요.
          </>
        ) : (
          <>
            <Link url={REPO}>Source code</Link> · Free software under the GNU GPL v3 or later. It comes with no warranty.
          </>
        )}
      </div>
      <div className="kl">
        {KO ? (
          <>
            <Link url="https://ffmpeg.org">FFmpeg</Link>(GPLv3)을 함께 넣었어요. 원본 코드는 <Link url={REPO + "/releases"}>릴리스 페이지</Link>에 있고, 함께
            넣은 프로그램의 라이선스 글은 앱 안 licenses 폴더에 있어요.
          </>
        ) : (
          <>
            Bundles <Link url="https://ffmpeg.org">FFmpeg</Link> (GPLv3). Its source code is on the <Link url={REPO + "/releases"}>releases page</Link>; license
            texts for all bundled programs are in the app&apos;s licenses folder.
          </>
        )}
      </div>
    </div>
  );
}

export const SetTab = memo(function SetTab({ c }: { c: Ctx }) {
  const [sec, setSec] = useState(0);
  const [more, setMore] = useState(false);
  const test = useDeviceTest(c);
  // 목록에서 다른 칸으로 갔다 와도 잰 값·펼침·열어 둔 ⓘ 가 남게 상태는 여기서 들고 있음
  const outInfo = useInfo(OUT_SET_INFO, undefined, t("저장 기본값", "Save defaults"));
  const devInfo = useInfo(DEV_INFO, undefined, t("계산 장치", "Compute device"));
  const spdInfo = useInfo(SPEED_INFO, undefined, t("가장 빠른 장치 찾기", "Find the fastest device"));
  const memInfo = useInfo(MEM_INFO, undefined, t("메모리", "Memory"));
  return (
    <section className={"page" + (c.tab === "set" ? " on" : "")} id="p-set">
      <nav className="setnav">
        {SECS.map((n, i) => (
          <button key={n} className={sec === i ? "on" : ""} onClick={() => setSec(i)}>
            {n}
          </button>
        ))}
      </nav>
      {sec === 0 && <OutSection c={c} info={outInfo} />}
      {sec === 1 && <DeviceSection c={c} test={test} info={devInfo} spdInfo={spdInfo} />}
      {sec === 2 && <MemSection c={c} more={more} setMore={setMore} info={memInfo} />}
      {sec === 3 && <ScreenSection c={c} />}
      {sec === 4 && <AboutSection />}
    </section>
  );
});
