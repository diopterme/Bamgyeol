// 4 저장·작업: 형식(환경설정 기본값에서 시작, 여기서 바꾸면 이 작업만) + 노란 경고 / 저장할 곳 / 작업 줄(하나씩 차례로, 끌어 순서 바꾸기)
import { memo, useEffect, useMemo, useState, type CSSProperties } from "react";
import { REMOTE, invoke, fileUrl, pick, reveal, type Info, type Job } from "../api";
import type { Ctx } from "../App";
import { defaultDest, dirOf, nameTail } from "../dest";
import { Icon } from "../icons";
import { KnobRow, Seg, knobsFor, useInfo } from "../Knobs";
import { summary, type Knob } from "../knobdefs";
import { CRF_MARKS, CRF_MAX, PF, VPROF, defOf, eff, fit, outView, type Out, type VFmt } from "../outdef";
import { dur } from "../util";
import { t } from "../i18n";

const LOSSLESS = new Set(["tiff", "png"]);
const HEAD: CSSProperties = { gridColumn: "1 / -1", fontWeight: 700 }; // 영상·사진 둘 다 저장할 때 칸 제목

function line(j: Job): string {
  const p = j.progress as Record<string, number | string>;
  const chunks = Number(p.chunks ?? 0),
    left = p.chunks_left !== undefined ? Number(p.chunks_left) : chunks;
  const saved = chunks ? t(`조각 ${chunks - left}/${chunks} 저장됨`, `Chunk ${chunks - left}/${chunks} saved`) : "";
  if (j.state === "run") {
    // 깜빡임 한 번 더 잡기: 두 번 돎(1 디노이즈해서 중간 저장 → 2 깜빡임만 다시) — 지금 몇째인지 앞에
    const step = Number(p.pass) === 1 ? t("디노이즈", "Denoise") : t("깜빡임 한 번 더", "Second flicker pass");
    const pass = p.passes ? t(`${p.pass}/${p.passes}단계 ${step} · `, `Step ${p.pass}/${p.passes} ${step} · `) : "";
    // 지금 빠르기로 남은 장을 저장하면 드라이브가 찰 것 같을 때(vn-render ev = disk)
    const need = Number(p.disk_need_gb),
      free = Number(p.disk_free_gb);
    const disk =
      need > free
        ? t(
            ` · 공간이 모자랄 것 같아요. 남은 공간은 ${free.toFixed(0)}GB 이고, 끝까지 약 ${need.toFixed(0)}GB 가 필요해요`,
            ` · Disk space may run out. ${free.toFixed(0)} GB free, about ${need.toFixed(0)} GB needed to finish`,
          )
        : "";
    if (j.message) return pass + j.message + disk;
    const spf = Number(p.sec_per_frame),
      eta = Number(p.eta_sec);
    return (
      pass +
        [
          saved,
          p.done !== undefined ? t(`${p.done}/${p.total}장`, `${p.done}/${p.total} frames`) : "",
          Number.isFinite(spf) ? t(`장당 ${spf.toFixed(1)}초`, `${spf.toFixed(1)} s per frame`) : "",
          Number.isFinite(eta) ? t(`남은 시간 약 ${dur(eta, 1)}`, `About ${dur(eta, 1)} left`) : "",
        ]
          .filter(Boolean)
          .join(" · ") +
        disk || t("시작하는 중…", "Starting…")
    );
  }
  if (j.state === "paused")
    return saved
      ? t(
          `멈췄어요. 조각 ${chunks - left}/${chunks}까지 저장했고, 이어하면 거기서부터 해요`,
          `Paused. Chunks up to ${chunks - left}/${chunks} are saved; resume continues from there`,
        )
      : t("멈췄어요. 이어하면 처음부터 해요", "Paused. Resume starts from the beginning");
  if (j.state === "failed") return t("실패했어요. ", "Failed. ") + j.message;
  if (j.state === "done") {
    const extra = [
      p.video ? `${t("영상", "Video")} ${String(p.video).split(/[\\/]/).pop()}` : "",
      p.trails_still
        ? `${t("별 궤적", "Star trails")} ${String(p.trails ?? p.trails_still)
            .split(/[\\/]/)
            .pop()}`
        : "",
    ].filter(Boolean);
    return t("저장을 마쳤어요", "Saved") + (j.output ? ` (${j.output})` : "") + (extra.length ? " · " + extra.join(" · ") : "");
  }
  return t("차례 기다리는 중", "Waiting its turn");
}

function Thumb({ j }: { j: Job }) {
  const [url, setUrl] = useState("");
  const path = j.progress.thumb as string | undefined;
  const tick = j.progress.done;
  useEffect(() => {
    if (!path) return;
    let u = "",
      live = true;
    // 작업 줄 작은 그림은 꾸밈 — 못 받으면 빈 칸 그대로(진행 글이 따로 있음)
    fileUrl(path)
      .then(x => {
        if (live) {
          u = x;
          setUrl(x);
        } else URL.revokeObjectURL(x);
      })
      .catch(() => {}); // 위 주석과 같음
    return () => {
      live = false;
      if (u) URL.revokeObjectURL(u);
    };
  }, [path, tick]);
  return url ? <img className="th" src={url} alt="" /> : <div className="th" />;
}

/** 형식 설명은 ⓘ 에(화면엔 한 줄씩만) */
export const OUT_INFO = (
  <>
    <div>
      {t(
        "원본을 못 담는 형식이면 담을 수 있는 형식으로 바꾸고, 저장 탭에 노란 줄로 알려요. 8K 가 넘는 원본은 HEVC·H.264 에, HDR 원본은 H.264·JPG 에 못 담아요.",
        "If a format can't hold the source, it switches to one that can and shows a yellow line on the Save tab. Sources over 8K don't fit HEVC or H.264, and HDR sources don't fit H.264 or JPG.",
      )}
    </div>
    <div>
      {t(
        "영상 색·밝기를 자동으로 두면 원본 그대로예요. H.264 는 늘 일반 밝기·일반 색이에요. HDR 로 저장하면 10비트예요.",
        "With video color and brightness on Auto, they stay as in the source. H.264 is always SDR and standard color. Saving as HDR uses 10-bit.",
      )}
    </div>
    <div>
      {t(
        "낱장 사진은 폴더 안에 <영상 이름>_000001 … 처럼 생겨요. 영상에는 촬영 정보가 없어서 사진에도 안 붙어요.",
        "Single frames are saved in a folder as <video name>_000001 and so on. Videos have no capture info, so the photos have none either.",
      )}
    </div>
    <div>
      {t(
        "사진 묶음을 영상만 저장하면 사진을 안 써서 그만큼 빠르고 자리도 적게 써요.",
        "Saving only the video from a photo sequence skips writing photos, so it is faster and uses less space.",
      )}
    </div>
    <div>
      {t(
        "사진 밝기를 HDR 에서 일반으로 바꾸면 밝은 곳을 눌러 담아요. 일반에서 HDR 로 바꾸면 흰색이 203nit 가 되고 더 밝아지지는 않아요. JPG 는 늘 일반 밝기예요.",
        "Converting photos from HDR to SDR compresses the bright areas. Converting from SDR to HDR puts white at 203 nits and nothing gets brighter. JPG is always SDR.",
      )}
    </div>
  </>
);

type PickProps = { o: Out; set: (p: Partial<Out>) => void; photo: boolean; info?: Info | null; detail: boolean };
type View = ReturnType<typeof outView>;
const TONES: [string, string | null][] = [
  [t("자동", "Auto"), null],
  [t("일반 (SDR)", "SDR"), "sdr"],
  ["HDR HLG", "hlg"],
  ["HDR PQ", "pq"],
];

/** 영상 화질: 막대 + 숫자 + 이름 붙은 자리 */
function CrfPick({ crf, set }: { crf: number; set: (p: Partial<Out>) => void }) {
  return (
    <>
      <span className="l">{t("화질", "Quality")}</span>
      <div className="crf">
        <input
          type="range"
          min={0}
          max={CRF_MAX}
          value={CRF_MAX - crf}
          aria-label={t("화질", "Quality")}
          onChange={ev => set({ vcrf: CRF_MAX - +ev.target.value })}
        />
        <input
          type="number"
          min={0}
          max={CRF_MAX}
          value={crf}
          aria-label={t("화질 숫자", "Quality value")}
          onChange={ev => {
            const v = Math.round(+ev.target.value);
            if (ev.target.value !== "" && v >= 0 && v <= CRF_MAX) set({ vcrf: v });
          }}
        />
        <div className="marks">
          {CRF_MARKS.map(([n, v]) => (
            <button key={n} className={v === crf ? "on" : ""} onClick={() => set({ vcrf: v })}>
              {n}
            </button>
          ))}
        </div>
      </div>
    </>
  );
}

/** 영상 칸: 형식 · 프로파일 · 화질 (+ 색·밝기). H.264 는 늘 일반 색·밝기 */
function VideoPick({ o, set, photo, detail, v }: PickProps & { v: View }) {
  const h264 = o.vfmt === "h264";
  return (
    <div className="chg-panel">
      {photo && (
        <span className="l" style={HEAD}>
          {o.out === "both" ? t("같이 저장할 영상", "Video saved alongside") : t("영상", "Video")}
        </span>
      )}
      <span className="l">{t("형식", "Format")}</span>
      <Seg
        items={
          [
            ["ProRes", "prores"],
            ["HEVC (H.265)", "hevc"],
            ["H.264", "h264"],
          ] as [string, VFmt][]
        }
        value={o.vfmt}
        onChange={x => set({ vfmt: x })}
      />
      <span className="l">{t("프로파일", "Profile")}</span>
      <Seg items={VPROF[o.vfmt]} value={v.prof} onChange={x => set({ vprof: x })} disabled={h264} />
      {v.crf !== null && <CrfPick crf={v.crf} set={set} />}
      {detail && (
        <>
          <span className="l">{t("색", "Color")}</span>
          <Seg
            items={[
              [t("자동", "Auto"), null],
              [t("일반 (BT.709)", "Standard (BT.709)"), "bt709"],
              [t("넓은 (P3)", "Wide (P3)"), "p3"],
              [t("아주 넓은 (2020)", "Very wide (2020)"), "bt2020"],
            ]}
            value={h264 ? "bt709" : (o.vcol ?? null)}
            onChange={x => set({ vcol: x })}
            disabled={h264}
          />
          <span className="l">{t("밝기", "Tone")}</span>
          <Seg items={TONES} value={h264 ? "sdr" : (o.vtone ?? null)} onChange={x => set({ vtone: x })} disabled={h264} />
        </>
      )}
    </div>
  );
}

/** 사진 칸: 형식 (+ 색·밝기·비트). JPG 는 늘 일반 밝기 */
function PhotoPick({ o, set, photo, detail, v }: PickProps & { v: View }) {
  const { e, withVideo, fbits } = v;
  return (
    <div className="chg-panel">
      {photo && withVideo && (
        <span className="l" style={HEAD}>
          {t("사진", "Photos")}
        </span>
      )}
      <span className="l">{t("형식", "Format")}</span>
      <Seg
        items={photo ? [[t("원본과 같게", "Same as source"), null] as [string, string | null], ...PF] : PF}
        value={o.pfmt}
        onChange={x => set({ pfmt: x })}
      />
      {detail && (
        <>
          <span className="l">{t("색", "Color")}</span>
          <Seg
            items={[
              [t("자동", "Auto"), null],
              [t("일반 (sRGB)", "Standard (sRGB)"), "bt709"],
              [t("넓은 (P3)", "Wide (P3)"), "p3"],
              [t("아주 넓은 (2020)", "Very wide (2020)"), "bt2020"],
            ]}
            value={o.pcol}
            onChange={x => set({ pcol: x })}
          />
          <span className="l">{t("밝기", "Tone")}</span>
          <Seg items={TONES} value={e?.target === "jpg" ? "sdr" : o.ptone} onChange={x => set({ ptone: x })} disabled={e?.target === "jpg"} />
          <span className="l">{t("비트", "Bit depth")}</span>
          <Seg
            items={[[t("자동", "Auto"), null] as [string, number | null], ...fbits.map(b => [t(b + "비트", b + "-bit"), b] as [string, number | null])]}
            value={o.pbits && fbits.includes(o.pbits) ? o.pbits : null}
            onChange={x => set({ pbits: x })}
            disabled={fbits.length < 2}
          />
        </>
      )}
    </div>
  );
}

/** 저장 형식 고르기 칸(저장 탭 [바꾸기]·환경설정 기본값이 같이 씀). info 없으면 = 환경설정(원본 모름), detail = 색·밝기·비트 줄 */
export function OutPick(p: PickProps) {
  const { o, set, photo, info } = p;
  const v = outView(o, photo, info);
  const OUTS: [string, Out["out"]][] = photo
    ? [
        [t("사진", "Photos"), "photos"],
        [t("사진 + 영상", "Photos + video"), "both"],
        [t("영상만", "Video only"), "video"],
      ]
    : [
        [t("영상", "Video"), "video"],
        [t("낱장 사진", "Single frames"), "frames"],
      ];
  return (
    <>
      <div className="chg-panel">
        <span className="l">{t("저장할 것", "Output")}</span>
        <Seg items={OUTS} value={o.out} onChange={x => set({ out: x })} />
      </div>
      {v.withVideo && <VideoPick {...p} v={v} />}
      {v.photoOut && <PhotoPick {...p} v={v} />}
    </>
  );
}

type DragState = { drag: number | null; setDrag: (id: number | null) => void; over: number | null; setOver: (id: number | null) => void };

/** 작업 줄 한 줄 오른쪽 단추: 멈춤 · 이어하기 · 잠깐 빼 두기 · 빼기 · 결과 보기/폴더 */
function JobButtons({ c, j }: { c: Ctx; j: Job }) {
  const act = (a: string) => invoke("job_act", { id: j.id, act: a }).catch(e => c.toast(String(e)));
  return (
    <div className="bt">
      {j.state === "run" && (
        <button className="btn sm" onClick={() => act("stop")}>
          {t("멈춤", "Pause")}
        </button>
      )}
      {(j.state === "paused" || j.state === "failed") && (
        <button className="btn sm pri" onClick={() => act("resume")}>
          {t("이어하기", "Resume")}
        </button>
      )}
      {j.state === "wait" && (
        <button className="btn sm" onClick={() => act("stop")}>
          {t("잠깐 빼 두기", "Set aside")}
        </button>
      )}
      {j.state !== "run" && (
        <button className="btn sm" onClick={() => act("remove")}>
          {t("빼기", "Remove")}
        </button>
      )}
      {!REMOTE && (
        <button
          className="btn sm"
          onClick={() => reveal(j.output && j.state === "done" ? j.output : j.dest ? dirOf(j.dest) : j.out).catch(e => c.toast(String(e)))}
        >
          {j.state === "done" ? t("결과 보기", "Show result") : t("폴더", "Folder")}
        </button>
      )}
    </div>
  );
}

/** 작업 줄 한 줄: 끌어 순서 바꾸기 + 멈춤·이어하기·빼기·폴더 */
function JobRow({ c, j, i, d }: { c: Ctx; j: Job; i: number; d: DragState }) {
  const p = j.progress as Record<string, number>;
  const pc = j.state === "done" ? 100 : p.total ? (p.done / p.total) * 100 : 0;
  return (
    <div
      className={`qrow ${j.state}${d.drag === j.id ? " dragging" : ""}${d.over === j.id ? " over" : ""}`}
      draggable
      onDragStart={() => d.setDrag(j.id)}
      onDragEnd={() => {
        d.setDrag(null);
        d.setOver(null);
      }}
      onDragOver={e => {
        e.preventDefault();
        d.setOver(j.id);
      }}
      onDrop={e => {
        e.preventDefault();
        if (d.drag !== null && d.drag !== j.id) invoke("job_move", { id: d.drag, to: i }).catch(er => c.toast(String(er)));
        d.setDrag(null);
        d.setOver(null);
      }}
    >
      <span className="hd">⋮⋮</span>
      <Thumb j={j} />
      <div style={{ minWidth: 0 }}>
        <div className="nm" title={j.src}>
          {j.kind ? (
            <span className="chip ac" style={{ marginRight: 6 }}>
              {j.kind === "test" ? t("구간 시험", "Range test") : t("속도 재기", "Speed test")}
            </span>
          ) : null}
          {j.name}
        </div>
        <div className="ln">{j.summary}</div>
        <div className="ln">{line(j)}</div>
        <div className="bar2">
          <i style={{ width: pc + "%" }} />
        </div>
      </div>
      <JobButtons c={c} j={j} />
    </div>
  );
}

/** 오른쪽 칸: 작업 줄(끝난 구간 시험·속도 재기는 감춤 — 결과는 섞기 탭·환경설정에 나옴) */
function JobQueue({ c }: { c: Ctx }) {
  const [drag, setDrag] = useState<number | null>(null);
  const [over, setOver] = useState<number | null>(null);
  const d = { drag, setDrag, over, setOver };
  const shown = c.jobs.filter(j => !(j.kind && j.state === "done"));
  return (
    <div className="col">
      <div className="row">
        <h4 style={{ margin: 0, fontSize: "var(--fs3)" }}>{t("작업 줄", "Queue")}</h4>
        <span className="sub">
          {t("맨 위부터 하나씩 차례로 돌아요. 줄을 끌어 순서를 바꿀 수 있어요.", "Jobs run one at a time from the top. Drag a row to change the order.")}
        </span>
      </div>
      {shown.length === 0 && (
        <div className="sub qempty">
          {t('아직 없어요. 섞기 탭이나 왼쪽의 "작업 줄에 넣기"를 누르세요.', 'Nothing yet. Click "Add to queue" on the Blend tab or on the left.')}
        </div>
      )}
      {shown.map(j => (
        <JobRow key={j.id} c={c} j={j} i={c.jobs.indexOf(j)} d={d} />
      ))}
    </div>
  );
}

/** 이 원본의 저장 형식: 환경설정 기본값(못 담는 조합은 바꿈)에서 시작 — 원본을 열거나 기본값이 바뀌면 다시 */
function useOut(c: Ctx) {
  const { info } = c;
  const base = useMemo(() => (info ? fit(defOf(c.prefs.outDef, info), info) : null), [info, c.prefs.outDef]);
  const [o, setO] = useState<Out>(() => base?.o ?? c.prefs.outDef.video);
  useEffect(() => {
    if (base) setO(base.o);
  }, [base]);
  return { base, o, setO };
}

/** 지금 고른 형식으로 무엇을 저장하나 + 못 담는 조합(빨간 줄) */
function outChecks(o: Out, info: Info | null) {
  const e = info ? eff(o, info) : null;
  const photoOut = !!e?.photoOut,
    withVideo = !!e?.withVideo;
  return {
    e,
    photo: !!info && info.kind !== "video",
    photoOut,
    withVideo,
    target: e?.target ?? "tiff",
    hdr8: !!e && photoOut && e.pTone !== "sdr" && e.pBits < 10,
    over8k: !!e && withVideo && o.vfmt !== "prores" && e.big,
  };
}
type Checks = ReturnType<typeof outChecks>;

/** 결과 자리·이름(이 작업만): 비우면 기본 "<원본>_denoised…", 확장자는 형식이 정함 */
function useDest(c: Ctx, o: Out, k: Checks) {
  const { info, A, D } = c;
  const { photo, photoOut } = k;
  const [fname, setFname] = useState<string | null>(null);
  useEffect(() => setFname(null), [info?.path]);
  const destVideo = info && (!photo ? o.out === "video" : !photoOut) && o.vfmt !== "prores" ? o.vfmt : null;
  const parent = info ? c.prefs.outDir[info.path] : undefined;
  const as = { frames: !photo && photoOut, videoOnly: photo && !photoOut, tail: info ? nameTail(A, D, o, info) : "" };
  const at = parent ?? c.prefs.outDef.dest ?? undefined;
  const auto0 = info ? defaultDest(info, destVideo, at, as) : "";
  const folderOut = (photo && photoOut) || as.frames;
  const ext = folderOut ? "" : (auto0.match(/\.[^.\\/]+$/)?.[0] ?? "");
  const stem0 = auto0.slice(dirOf(auto0).length + 1, auto0.length - ext.length);
  const nameBad = fname !== null && (!fname.trim() || /[\\/:*?"<>|]/.test(fname) || /^\.+$/.test(fname.trim()));
  const dest = info ? defaultDest(info, destVideo, at, { ...as, name: fname?.trim() || stem0 }) : "";
  return { fname, setFname, parent, auto0, ext, stem0, nameBad, dest };
}
type Dest = ReturnType<typeof useDest>;

type FormatIn = { c: Ctx; o: Out; setO: (o: Out) => void; base: ReturnType<typeof useOut>["base"]; k: Checks };

/** 저장 형식 칸: 기본값으로 · 바꾼 알림 · 형식 고르기 · 노란/빨간 줄 · 사진 저장 손잡이 */
function FormatCard({ c, o, setO, base, k }: FormatIn) {
  const { info, A, D } = c;
  const { e, photo, photoOut, withVideo, target, hdr8, over8k } = k;
  const [more, setMore] = useState(false);
  const [ib, ibox] = useInfo(OUT_INFO, undefined, t("저장 형식", "Output format"));
  const picked = !!base && JSON.stringify(o) !== JSON.stringify(base.o);
  return (
    <div className="card">
      <h4>
        {t("저장 형식", "Output format")} <span className="sub small">{info ? (photo ? t("사진 묶음", "Photo sequence") : t("영상", "Video")) : ""}</span> {ib}
        {/* 설명 줄 없이 기본값 단추만 제목 줄 오른쪽 */}
        {info && (
          <button
            className="btn sm"
            style={{ marginLeft: "auto" }}
            disabled={!picked}
            title={t("환경설정에서 정한 기본값으로", "Back to the default set in Settings")}
            onClick={() => setO(base!.o)}
          >
            {t("↺ 기본값으로", "↺ Default")}
          </button>
        )}
      </h4>
      {ibox}
      {!info && (
        <div className="sub">
          {t("원본을 열면 환경설정의 저장 기본값으로 시작해요.", "When you open a source, it starts from the Save defaults in Settings.")}
        </div>
      )}
      {info && (
        <>
          {!picked &&
            base!.notes.map(n => (
              <div key={n} className="warnline">
                {n}
              </div>
            ))}
          <OutPick o={o} set={p => setO({ ...o, ...p })} photo={photo} info={info} detail />
          {withVideo && o.vfmt === "h264" && e!.hdr && (
            <div className="warnline">
              {t(
                "H.264 는 HDR 을 못 담아 일반 밝기로 바꿔 저장해요. HDR 을 지키려면 HEVC·ProRes 를 고르세요.",
                "H.264 can't hold HDR, so it saves as SDR. To keep HDR, choose HEVC or ProRes.",
              )}
            </div>
          )}
          {over8k && (
            <div className="errline">
              {t("이 형식은 8K(8192×4320)까지만 돼요. ProRes 나 사진 저장을 쓰세요.", "This format only goes up to 8K (8192×4320). Use ProRes or save photos.")}
            </div>
          )}
          {hdr8 && (
            <div className="errline">
              {t(
                'HDR 은 10비트 이상이 필요해요. 8비트로 저장하려면 밝기를 "일반 (SDR)" 로 고르세요.',
                'HDR needs 10-bit or more. To save 8-bit, set Brightness to "SDR".',
              )}
            </div>
          )}
          {photoOut && target === "jpg" && e!.hdr && (
            <div className="warnline">{t("JPG 는 HDR 을 못 담아 일반 밝기로 바꿔 저장해요.", "JPG can't hold HDR, so it saves as SDR.")}</div>
          )}
          {photoOut && !LOSSLESS.has(target) && (
            <div style={{ marginTop: 10 }}>
              <div className="kg" style={{ marginTop: 0 }}>
                {t(`${target.toUpperCase()} 저장 손잡이`, `${target.toUpperCase()} save settings`)}
              </div>
              <button className="mb" onClick={() => setMore(!more)}>
                {more ? "▾" : "▸"} {t(`화질 세부 ${knobsFor(target as Knob["g"]).length}개`, `Quality details (${knobsFor(target as Knob["g"]).length})`)}
              </button>
              {more && knobsFor(target as Knob["g"]).map(x => <KnobRow key={x.k} x={x} S={A} D={D} set={c.setA} lumaAuto={c.lumaAuto} />)}
            </div>
          )}
        </>
      )}
    </div>
  );
}

/** 폴더: 지금 자리 + 기본 자리로 · 바꾸기(이 원본만 기억) */
function DestFolder({ c, auto0, parent }: { c: Ctx; auto0: string; parent?: string }) {
  const { info } = c;
  return (
    <div className="autol">
      <span>{info ? dirOf(auto0) : "—"}</span>
      {parent && (
        <button
          className="btn sm"
          onClick={() => {
            const { [info!.path]: _, ...rest } = c.prefs.outDir;
            c.setPrefs({ outDir: rest });
          }}
        >
          {t("↺ 기본 자리", "↺ Default folder")}
        </button>
      )}
      <button
        className="btn sm"
        disabled={!info}
        onClick={async () => {
          const d = await pick(true);
          if (d && info) c.setPrefs({ outDir: { ...c.prefs.outDir, [info.path]: d } });
        }}
      >
        {t("바꾸기", "Change")}
      </button>
    </div>
  );
}

/** 저장할 곳 칸: 폴더(기본 자리·바꾸기) + 결과 이름 */
function DestCard({ c, d }: { c: Ctx; d: Dest }) {
  const { info } = c;
  const { fname, setFname, parent, auto0, ext, stem0, nameBad } = d;
  return (
    <div className="card">
      <h4>{t("저장할 곳", "Destination")}</h4>
      <div className="chg-panel dest">
        <span className="l">{t("폴더", "Folder")}</span>
        <DestFolder c={c} auto0={auto0} parent={parent} />
        <span className="l">{t("이름", "Name")}</span>
        <div className="autol">
          <input
            className="fname"
            value={fname ?? stem0}
            disabled={!info}
            spellCheck={false}
            aria-label={t("결과 이름", "Result name")}
            onChange={ev => setFname(ev.target.value === stem0 ? null : ev.target.value)}
          />
          {ext && (
            <span className="sub" style={{ flex: "none" }}>
              {ext}
            </span>
          )}
          {fname !== null && (
            <button className="btn sm" onClick={() => setFname(null)}>
              {t("↺ 기본 이름", "↺ Default name")}
            </button>
          )}
        </div>
      </div>
      {nameBad && (
        <div className="errline">
          {t('이름이 비었거나 쓸 수 없는 글자(\\ / : * ? " < > |)가 있어요.', "The name is empty or has characters that aren't allowed (\\ / : * ? \" < > |).")}
        </div>
      )}
    </div>
  );
}

export const SaveTab = memo(function SaveTab({ c }: { c: Ctx }) {
  const { info, A, D } = c;
  const { base, o, setO } = useOut(c);
  const k = outChecks(o, info);
  const d = useDest(c, o, k);
  return (
    <section className={"page" + (c.tab === "save" ? " on" : "")} id="p-save">
      <div className="col">
        <FormatCard c={c} o={o} setO={setO} base={base} k={k} />
        <DestCard c={c} d={d} />
        <button
          className="btn go"
          style={{ padding: 10, justifyContent: "center" }}
          disabled={!info || k.over8k || k.hdr8 || d.nameBad}
          onClick={() => c.addJob(A, { summary: summary(A, D), dest: d.dest }, o)}
        >
          <Icon name="send" />
          {t("작업 줄에 넣기", "Add to queue")}
        </button>
        {c.sys && !c.sys.renderer_ok && (
          <div className="errline">
            {t("완성본 만드는 프로그램(vn-render)을 못 찾았어요: ", "Can't find the render program (vn-render): ")}
            {c.sys.renderer}
          </div>
        )}
      </div>

      <JobQueue c={c} />
    </section>
  );
});
