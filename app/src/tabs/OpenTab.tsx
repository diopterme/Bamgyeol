// 1 열기: 처음엔 가운데 중간 크기 끌어 놓는 칸 → 열면 위쪽 띠로 접힘, 가운데 장 그림 크게,
// 여는 동안 단계 목록·쉬운 설명·장 수·시간 + 그만두기(Esc), 연 뒤 ✕ 닫기, 다 열리면 3초 세고 미리보기로.
// 전체 밝기 훑기는 열 때 안 하고 고를 때만
import { memo, useEffect, useRef, useState } from "react";
import { REMOTE, onDrop, pick } from "../api";
import type { Ctx } from "../App";
import { Icon } from "../icons";
import { ScanAll } from "../Timeline";
import { useDismiss } from "../util";
import { KO, t } from "../i18n";

export const TONE: Record<string, string> = { pq: "HDR (PQ)", hlg: "HDR (HLG)", sdr: t("일반 밝기", "SDR") };
export const GAMUT: Record<string, string> = {
  bt2020: t("아주 넓은 색 (BT.2020)", "Very wide color (BT.2020)"),
  p3: t("넓은 색 (P3)", "Wide color (P3)"),
  bt709: t("일반 색 (BT.709)", "Standard color (BT.709)"),
};
const KIND: Record<string, string> = {
  video: t("영상", "Video"),
  photo: t("사진 묶음", "Photo sequence"),
  raw: t("RAW 사진 묶음", "RAW photo sequence"),
};
const UNTAG: Record<string, string> = {
  primaries: t("색 범위", "color primaries"),
  transfer: t("밝기 방식", "transfer"),
  matrix: t("색 변환", "color matrix"),
};

// 뒤쪽이 보내는 차례대로(session.rs build): [단계, 이름, 쉬운 설명]
const STEPS: [string, string, string][] = [
  [
    "probe",
    t("파일 살펴보기", "Read file info"),
    t("크기와 장 수, 색을 읽고 가운데 장을 꺼내요", "Reads size, frame count and color, then pulls out the middle frame"),
  ],
  [
    "luma",
    t("보는 장 근처 읽기", "Read frames near the view"),
    t(
      "가운데 장 앞뒤를 작게 풀어 밝기를 재요. 이 단계가 가장 오래 걸려요",
      "Decodes small copies of the frames around the middle one to measure brightness. This step takes longest",
    ),
  ],
  ["sky", t("하늘과 땅 나누기", "Separate sky and ground"), t("별이 도는 하늘과 멈춘 땅을 갈라요", "Splits the turning, starry sky from the still ground")],
  ["flicker", t("깜빡임 재기", "Measure flicker"), t("장마다 밝기가 튀는 정도를 재요", "Measures how much brightness jumps from frame to frame")],
];
const COUNTDOWN = 3; // 다 열린 뒤 이만큼 세고 미리보기로(무엇을 열었는지 볼 틈)

function ago(ms: number) {
  const m = (Date.now() - ms) / 60000;
  if (m < 60) return t("방금", "just now");
  if (m < 60 * 24) return t(`${Math.round(m / 60)}시간 전`, `${Math.round(m / 60)} h ago`);
  return t(`${Math.round(m / 60 / 24)}일 전`, `${Math.round(m / 60 / 24)} days ago`);
}

const sec = (ms: number) => {
  const s = Math.max(0, ms / 1000).toFixed(1);
  return t(`${s}초`, `${s} s`);
};

/** 끌어 놓는 칸(열면 위쪽 띠로 접힘) + 파일·폴더 고르기 단추 */
function Drop({ opened, over, openPath }: { opened: boolean; over: boolean; openPath: (p: string) => void }) {
  const open = async (dir: boolean) => {
    const p = await pick(dir);
    if (p) openPath(p);
  };
  return (
    <div className={"drop" + (opened ? " slim" : "") + (over ? " over" : "")}>
      {!opened && (
        <div className="big">
          {REMOTE
            ? t("서버에 있는 영상 파일이나 사진 폴더를 고르세요", "Choose a video file or photo folder on the server")
            : t("영상 파일이나 사진 폴더를 끌어 놓으세요", "Drop a video file or photo folder here")}
        </div>
      )}
      <div className="row">
        <button className={"btn" + (opened ? "" : " pri")} onClick={() => open(false)}>
          <Icon name="open" />
          {t("영상 파일 고르기", "Choose video file")}
        </button>
        <button className="btn" onClick={() => open(true)}>
          <Icon name="open" />
          {t("사진 폴더 고르기", "Choose photo folder")}
        </button>
      </div>
      {!opened && (
        <div className="small">
          {t(
            "영상: ProRes·HEVC·H.264 등 · 사진 묶음: JXL·TIFF·PNG·JPG·HEIC·AVIF·RAW 가 든 폴더",
            "Video: ProRes, HEVC, H.264 and more · Photo sequence: a folder of JXL, TIFF, PNG, JPG, HEIC, AVIF or RAW",
          )}
        </div>
      )}
    </div>
  );
}

function Recent({ c }: { c: Ctx }) {
  return (
    <div className="card recent">
      <h4>{t("최근 연 것", "Recent")}</h4>
      {c.prefs.recent.length === 0 && <div className="sub">{t("없음", "None")}</div>}
      {c.prefs.recent.map(r => (
        <button key={r.path} onClick={() => c.openPath(r.path)} title={r.path}>
          <b>{r.name}</b>
          <span>
            {KIND[r.kind] ?? ""}, {ago(r.when)}
          </span>
        </button>
      ))}
    </div>
  );
}

/** 창에 끌어 놓기(칸이 접혀 자리가 바뀌어도 한 번만 붙여 둠) */
function useDropOpen(openPath: (p: string) => void, setOver: (o: boolean) => void) {
  useEffect(() => {
    const un = onDrop((paths, o) => {
      setOver(o);
      if (paths?.length) openPath(paths[0]);
    });
    return () => {
      un.then(f => f());
    };
  }, [openPath, setOver]);
}

/** 여는 동안 Esc = 그만두기 */
function useEscStop(on: boolean, closeSource: () => void) {
  useEffect(() => {
    if (!on) return;
    const key = (e: KeyboardEvent) => {
      if (e.key === "Escape") closeSource();
    };
    window.addEventListener("keydown", key);
    return () => window.removeEventListener("keydown", key);
  }, [on, closeSource]);
}

/** 연 뒤(여는 중 포함): 왼쪽 큰 그림 + 그만두기·다 열림, 오른쪽 원본 정보·진행·훑기·최근 */
function Opened({ c, loading, recent }: { c: Ctx; loading: boolean; recent: React.ReactNode }) {
  const { scan } = c;
  return (
    <div className="opn">
      <div className="opl">
        <Picture c={c} />
        {loading ? (
          <div className="row">
            <button className="btn stop" onClick={c.closeSource}>
              {t("■ 그만두기 (Esc)", "■ Cancel (Esc)")}
            </button>
          </div>
        ) : (
          <Done c={c} />
        )}
      </div>
      <div className="opr">
        <InfoCard c={c} />
        {loading && <Progress c={c} />}
        {scan?.step === "error" && <div className="errline">{scan.text}</div>}
        {c.ready && <ScanAll c={c} />}
        {!loading && recent}
      </div>
    </div>
  );
}

export const OpenTab = memo(function OpenTab({ c }: { c: Ctx }) {
  const { info, scan, tab, closeSource, openPath } = c;
  const [over, setOver] = useState(false);
  const loading = !!scan && scan.step !== "ready" && scan.step !== "error";
  const opened = !!info || loading;

  useDropOpen(openPath, setOver);
  useEscStop(loading && tab === "open", closeSource);

  const drop = <Drop opened={opened} over={over} openPath={openPath} />;
  const recent = <Recent c={c} />;

  return (
    <section className={"page" + (c.tab === "open" ? " on" : "") + (opened ? " opened" : "")} id="p-open">
      {!opened ? (
        <div className="first">
          {drop}
          {scan?.step === "error" && <div className="errline">{scan.text}</div>}
          {recent}
        </div>
      ) : (
        <>
          {drop}
          <Opened c={c} loading={loading} recent={recent} />
        </>
      )}
    </section>
  );
});

/** 가운데 장 그림: 칸에 맞춰 크게(비율 그대로), 위에 이름·몇 번째 장, 다 열리면 ✕ 닫기 */
function Picture({ c }: { c: Ctx }) {
  const box = useRef<HTMLDivElement>(null);
  const cv = useRef<HTMLCanvasElement>(null);
  const [bw, setBw] = useState({ w: 0, h: 0 });
  const { info, pic } = c;

  useEffect(() => {
    const el = box.current;
    if (!el) return;
    const ro = new ResizeObserver(() => setBw({ w: el.clientWidth, h: el.clientHeight }));
    ro.observe(el);
    return () => ro.disconnect();
  }, []);

  useEffect(() => {
    const el = cv.current;
    if (!el || !pic) return;
    el.width = pic.w;
    el.height = pic.h;
    const img = new ImageData(pic.w, pic.h);
    for (let p = 0; p < pic.w * pic.h; p++) {
      img.data.set(pic.rgb.subarray(p * 3, p * 3 + 3), p * 4);
      img.data[p * 4 + 3] = 255;
    }
    el.getContext("2d")!.putImageData(img, 0, 0);
  }, [pic]);

  const [iw, ih] = pic ? [pic.w, pic.h] : info ? [info.width, info.height] : [16, 9];
  const s = Math.min(bw.w / iw, bw.h / ih) || 0;
  const mid = info ? Math.floor(info.frames / 2) : 0;
  return (
    <div className="pic" ref={box}>
      <div className="picin" style={{ width: iw * s, height: ih * s }}>
        <canvas ref={cv} style={{ display: pic ? "block" : "none" }} />
        {!pic && (
          <div className="wait">{c.scan?.step === "error" ? t("그림 없음", "No picture") : t("가운데 장 꺼내는 중…", "Pulling out the middle frame…")}</div>
        )}
        {info && (
          <span className="nm">{KO ? `${info.name}, ${KIND[info.kind]} ${info.frames}장` : `${info.name}, ${KIND[info.kind]}, ${info.frames} frames`}</span>
        )}
        {info && <span className="at">{t(`가운데 장 ${mid + 1}번째`, `Middle frame: #${mid + 1}`)}</span>}
        {info && (c.scan?.step === "ready" || c.scan?.step === "error") && (
          <button className="x" onClick={c.closeSource}>
            {t("✕ 닫기", "✕ Close")}
          </button>
        )}
      </div>
    </div>
  );
}

function InfoCard({ c }: { c: Ctx }) {
  const { info } = c;
  if (!info)
    return (
      <div className="card">
        <h4>{t("열린 원본", "Opened source")}</h4>
        <div className="sub">{t("파일 살펴보는 중…", "Reading file info…")}</div>
      </div>
    );
  const untagged = info.untagged.map(u => UNTAG[u] ?? u).join(", ");
  return (
    <div className="card">
      <h4>{t("열린 원본", "Opened source")}</h4>
      <dl className="kv2">
        <dt>{t("이름", "Name")}</dt>
        <dd>{info.name}</dd>
        <dt>{t("종류", "Type")}</dt>
        <dd>
          {KIND[info.kind]}
          {info.kind !== "video" ? ` · ${info.format.toUpperCase()}` : ""}
        </dd>
        <dt>{t("크기", "Size")}</dt>
        <dd>
          {info.width}×{info.height}, {t(`${info.frames}장`, `${info.frames} frames`)}
          {info.kind === "video" ? `, ${info.fps.toFixed(2).replace(/\.00$/, "")}${t("장/초", " fps")}` : ""}
        </dd>
        <dt>{t("비트", "Bit depth")}</dt>
        <dd>{t(`${info.bits}비트`, `${info.bits}-bit`)}</dd>
        <dt>{t("밝기·색", "Brightness · color")}</dt>
        <dd>
          {TONE[info.transfer] ?? info.transfer}, {GAMUT[info.primaries] ?? info.primaries}
        </dd>
      </dl>
      {info.untagged.length > 0 && (
        <div className="warnline">
          <span>
            {KO
              ? `원본에 ${untagged} 표시가 없어요. 일반 색과 일반 밝기로 보고 저장해요`
              : `The source has no ${untagged} tag. It is read and saved as standard color and SDR`}
          </span>
        </div>
      )}
    </div>
  );
}

/** 여는 동안: 단계 목록(끝난 것 ✔·걸린 시간, 지금 것 ●·설명·장 수) + 전체 막대 + 지난 시간·이 단계 남은 시간 */
const leftText = (s: number) => t(`이 단계 남은 시간 약 ${s}초`, `About ${s} s left in this step`);

function Progress({ c }: { c: Ctx }) {
  const scan = c.scan!;
  const [now, setNow] = useState(() => Date.now());
  useEffect(() => {
    const id = window.setInterval(() => setNow(Date.now()), 250);
    return () => clearInterval(id);
  }, []);
  const cur = STEPS.findIndex(x => x[0] === scan.step);
  const startOf = (i: number) => scan.at[STEPS[i]?.[0]] ?? now;
  const t0 = scan.at.probe ?? now;
  const { done, total } = scan;
  // 막대: 살펴보기 10% · 근처 읽기 75%(장 수대로) · 하늘 10% · 깜빡임 5%
  const pct = [0, 10, 85, 95][cur] + (cur === 1 && total ? (75 * done) / total : 0);
  const lumaLeft = cur === 1 && done >= 2 ? ((now - startOf(1)) / done) * (total - done) : null;
  return (
    <div className="card">
      <h4>{t(`여는 중 ${Math.round(pct)}%`, `Opening ${Math.round(pct)}%`)}</h4>
      {STEPS.map(([id, name, say], i) => {
        const st = i < cur ? "ok" : i === cur ? "run" : "";
        return (
          <div key={id} className={"ost " + st}>
            <i>{st === "ok" ? "✔" : st === "run" ? "●" : "○"}</i>
            <b>{id === "luma" && total ? t(`보는 장 근처 ${total}장 읽기`, `Read ${total} frames near the view`) : name}</b>
            {id === "luma" && st === "run" && total > 0 && (
              <u>
                {done} / {t(`${total}장`, `${total} frames`)}
              </u>
            )}
            {st === "ok" && <span className="sub">{sec(startOf(i + 1) - startOf(i))}</span>}
            {st === "run" && <em>{say}</em>}
          </div>
        );
      })}
      <div className="bar2 big">
        <i style={{ width: pct + "%" }} />
      </div>
      <div className="otm">
        <span>{t(`지난 시간 ${sec(now - t0)}`, `Elapsed ${sec(now - t0)}`)}</span>
        <span>{cur === 1 ? (lumaLeft === null ? t("남은 시간 재는 중", "Estimating time left") : leftText(Math.max(1, Math.ceil(lumaLeft / 1000)))) : ""}</span>
      </div>
    </div>
  );
}

/** 다 열리면 3초 세고 2 정렬로(여기 머물기·다른 탭으로 가면 멈춤). null = 안 셈 */
function useCountdown(c: Ctx) {
  const { tab, setTab } = c;
  const [left, setLeft] = useState<number | null>(null);
  const gen = c.ready ? c.scan!.gen : -1;
  useEffect(() => {
    setLeft(gen >= 0 ? COUNTDOWN : null);
  }, [gen]);
  useEffect(() => {
    if (left === null) return;
    if (tab !== "open") return setLeft(null);
    if (left === 0) {
      setTab("prep");
      return setLeft(null);
    }
    const id = window.setTimeout(() => setLeft(left - 1), 1000);
    return () => clearTimeout(id);
  }, [left, tab, setTab]);
  return [left, setLeft] as const;
}

/** 바로 작업 줄에 ▾: 지난 설정 · 내 설정 */
function QueueMenu({ c, menu, setMenu }: { c: Ctx; menu: boolean; setMenu: (m: boolean) => void }) {
  const box = useDismiss(menu, () => setMenu(false));
  const add = (s: Ctx["A"]) => () => {
    c.addJob(s);
    setMenu(false);
  };
  return (
    <div className="menu" ref={box}>
      <button className="btn" onClick={() => setMenu(!menu)}>
        <Icon name="send" />
        {t("바로 작업 줄에 ▾", "Add to queue now ▾")}
      </button>
      {menu && (
        <div className="dd" onMouseLeave={() => setMenu(false)}>
          <button onClick={add(c.A)}>{t("지난 설정으로", "With last settings")}</button>
          {c.prefs.presets.length > 0 && <div className="sep" />}
          {c.prefs.presets.map(p => (
            <button key={p.name} onClick={add(p.settings)}>
              {t("내 설정: ", "My settings: ")}
              {p.name}
            </button>
          ))}
        </div>
      )}
    </div>
  );
}

/** 다 열림: 3초 세고 2 정렬로 + 정렬로·바로 작업 줄에 */
function Done({ c }: { c: Ctx }) {
  const [menu, setMenu] = useState(false); // 다시 열 동안(안 보일 때)도 그대로 둠
  const [left, setLeft] = useCountdown(c);
  if (!c.ready) return null;
  return (
    <>
      <div className="oban">
        <span>
          {t("✔ 다 열었어요", "✔ Opened")}
          {left !== null &&
            (KO ? (
              <>
                . <b>{left}초 뒤</b> 정렬로 넘어가요
              </>
            ) : (
              <>
                . Moving to Align in <b>{left} s</b>
              </>
            ))}
        </span>
        {left !== null && (
          <button className="btn sm" onClick={() => setLeft(null)}>
            {t("여기 머물기", "Stay here")}
          </button>
        )}
      </div>
      <div className="row" style={{ flexWrap: "wrap" }}>
        <button className="btn pri" onClick={() => c.setTab("prep")}>
          <Icon name="prep" />
          {t("정렬로", "Go to Align")}
        </button>
        <QueueMenu c={c} menu={menu} setMenu={setMenu} />
      </div>
    </>
  );
}
