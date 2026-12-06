// 준비 탭 그리는 도구: 그림 왼쪽 도구 막대 손·하늘 붓·지우개·네모 + 되돌리기 20번 + 그림 앱 단축키.
// 별 정렬 = 하늘 본을 칠함(붓질은 화면에 바로 그리고 손을 떼면 뒤쪽에 넘김), 그 밖(움직임 정렬·정렬 안 함) = 손·네모만.
import { useEffect, useRef, useState, type ReactNode } from "react";
import type { Ctx } from "./App";
import { skyFind, skyHist, skyMotion, skyPaint, skyUndo, type SkyHist } from "./api";
import { ZOOM_HOW } from "./Preview";
import { K, val } from "./knobdefs";
import { SKY_ALPHA, SKY_RGB } from "./overlay";
import { BOX_HINT } from "./NoiseCard";
import { KnobRow, useInfo } from "./Knobs";
import { SkyPic } from "./helppics";
import { t } from "./i18n";

export type Tool = "hand" | "brush" | "eraser" | "box";
type Dab = [number, number, number]; // 장 좌표 x, y, 반지름
type Stroke = { seq: number; sky: boolean; dabs: Dab[] };
const SKY_RGBA = `rgba(${SKY_RGB.join(",")},${SKY_ALPHA})`;
const RAD = { min: 6, max: 120, def: 30, step: 1.2 }; // [ ] 한 번 = 1.2배
const MAC = /Mac/.test(navigator.userAgent);
const CMD = MAC ? "⌘" : "Ctrl+";
const ALT = MAC ? "⌥" : "Alt";
const KEYS: Record<string, Tool> = { KeyH: "hand", KeyB: "brush", KeyE: "eraser", KeyM: "box" };
const NAME: Record<Tool, [string, string]> = {
  hand: [t("손", "Hand"), t("H · 스페이스 누르는 동안", "H · hold Space")],
  brush: [t("하늘 붓", "Sky brush"), "B"],
  eraser: [t("지우개", "Eraser"), "E"],
  box: [t("네모 (노이즈 크기 재기)", "Box (measure noise)"), "M"],
};
const ICON: Record<Tool | "undo" | "redo", ReactNode> = {
  hand: (
    <>
      <path d="M18 11V6a2 2 0 0 0-4 0" />
      <path d="M14 10V4a2 2 0 0 0-4 0v2" />
      <path d="M10 10.5V6a2 2 0 0 0-4 0v8" />
      <path d="M18 8a2 2 0 1 1 4 0v6a8 8 0 0 1-8 8h-2c-2.8 0-4.5-.9-6-2.3l-3.6-3.6a2 2 0 0 1 2.8-2.8L7 15" />
    </>
  ),
  brush: (
    <>
      <path d="m9.1 11.9 8-8a2.85 2.85 0 1 1 4 4l-8 8.1" />
      <path d="M7.1 14.9c-1.7 0-3 1.4-3 3 0 1.3-2.5 1.5-2 2 1.1 1.1 2.5 2 4 2 2.2 0 4-1.8 4-4a3 3 0 0 0-3-3z" />
    </>
  ),
  eraser: (
    <>
      <path d="m7 21-4.3-4.3a2.4 2.4 0 0 1 0-3.4l9.6-9.6a2.4 2.4 0 0 1 3.4 0l5.6 5.6a2.4 2.4 0 0 1 0 3.4L13 21" />
      <path d="M22 21H7" />
      <path d="m5 11 9 9" />
    </>
  ),
  box: <rect x="3" y="5" width="18" height="14" rx="1.5" strokeDasharray="3.2 2.4" />,
  undo: (
    <>
      <path d="M9 14 4 9l5-5" />
      <path d="M4 9h10.5a5.5 5.5 0 0 1 0 11H11" />
    </>
  ),
  redo: (
    <>
      <path d="m15 14 5-5-5-5" />
      <path d="M20 9H9.5a5.5 5.5 0 0 0 0 11H13" />
    </>
  ),
};
const Icon = ({ k }: { k: keyof typeof ICON }) => (
  <svg className="ico" viewBox="0 0 24 24">
    {ICON[k]}
  </svg>
);

type KeyActs = {
  step: (redo: boolean) => void;
  tools: Tool[];
  setTool: (t: Tool) => void;
  setHold: (h: "space" | "alt" | null) => void;
  setHide: (h: boolean) => void;
  setRad: (f: (r: number) => number) => void;
};

/** 그림 앱 단축키(준비 탭이 보일 때, 글 쓰는 칸 밖에서). 손잡이가 렌더마다 새로 생겨 매번 다시 붙임 */
function usePrepKeys(shown: boolean, k: KeyActs) {
  const { step, tools, setTool, setHold, setHide, setRad } = k;
  useEffect(() => {
    if (!shown) return;
    const typing = (e: KeyboardEvent) => (e.target as HTMLElement).closest?.("input, textarea");
    const down = (e: KeyboardEvent) => {
      if (typing(e)) return;
      const mod = e.metaKey || e.ctrlKey;
      if (mod && (e.code === "KeyZ" || e.code === "KeyY")) {
        e.preventDefault();
        return step(e.code === "KeyY" || e.shiftKey);
      }
      if (mod) return;
      if (e.code === "Space") {
        e.preventDefault();
        setHold("space");
      } else if (e.key === "Alt") {
        e.preventDefault();
        setHold("alt");
      } else if (e.code === "KeyO") setHide(true);
      else if (e.code === "BracketLeft") setRad(r => Math.max(RAD.min, Math.round(r / RAD.step)));
      else if (e.code === "BracketRight") setRad(r => Math.min(RAD.max, Math.round(r * RAD.step)));
      else if (KEYS[e.code] && tools.includes(KEYS[e.code])) setTool(KEYS[e.code]);
    };
    const up = (e: KeyboardEvent) => {
      if (e.code === "Space") e.preventDefault();
      if (e.code === "Space" || e.key === "Alt") setHold(null);
      if (e.code === "KeyO") setHide(false);
    };
    const blur = () => {
      setHold(null);
      setHide(false);
    };
    window.addEventListener("keydown", down);
    window.addEventListener("keyup", up);
    window.addEventListener("blur", blur);
    return () => {
      window.removeEventListener("keydown", down);
      window.removeEventListener("keyup", up);
      window.removeEventListener("blur", blur);
    };
  });
}

type Hist = { undo: number; redo: number };
type Draw = (ctx: CanvasRenderingContext2D, map: (x: number, y: number) => [number, number], s: number) => void;

/** 화면에만 그린 붓질(지우개 = 주황을 지움, 겹쳐 보기에서 땅은 투명) */
const drawStrokes =
  (strokes: Stroke[]): Draw =>
  (ctx, map, s) => {
    for (const st of strokes) {
      const path = new Path2D();
      for (const [x, y, r] of st.dabs) {
        const [px, py] = map(x, y);
        path.moveTo(px + r * s, py);
        path.arc(px, py, r * s, 0, 2 * Math.PI);
      }
      ctx.save();
      if (!st.sky) ctx.globalCompositeOperation = "destination-out";
      ctx.fillStyle = st.sky ? SKY_RGBA : "#000";
      ctx.fill(path);
      ctx.restore();
    }
  };

/** 붓질: 끄는 동안 화면에 그리고 손을 떼면 뒤쪽에 넘김(넘기는 중인 수 = pending) */
function useStrokes(sky: boolean, done: (h: SkyHist) => void, toast: (m: string) => void) {
  const [strokes, setStrokes] = useState<Stroke[]>([]); // 화면에만 그린 붓질(뒤쪽 겹쳐 보기에 들어오면 지움)
  const [pending, setPending] = useState(0); // 뒤쪽에 넘기는 중인 붓질(되돌리기와 차례가 엇갈리지 않게)
  const seq = useRef(0),
    acked = useRef(0),
    cur = useRef<Stroke | null>(null);
  const on = (dabs: Dab[], end: boolean, drop = false) => {
    if (drop) {
      const st = cur.current;
      cur.current = null;
      if (st) setStrokes(s => s.filter(x => x.seq !== st.seq));
      return;
    }
    if (!end) {
      const st = cur.current ?? (cur.current = { seq: ++seq.current, sky, dabs: [] });
      const next = { ...st, dabs: [...st.dabs, ...dabs] };
      cur.current = next;
      setStrokes(s => [...s.filter(x => x.seq !== next.seq), next]);
      return;
    }
    const st = cur.current;
    cur.current = null;
    if (!st) return;
    setPending(p => p + 1);
    skyPaint(st.dabs.map(([x, y, r]) => [x, y, r, st.sky ? 1 : 0]))
      .then(h => {
        acked.current = st.seq;
        done(h);
      })
      .catch(e => {
        setStrokes(s => s.filter(x => x.seq !== st.seq));
        toast(String(e));
      })
      .finally(() => setPending(p => p - 1));
  };
  // 뒤쪽 겹쳐 보기가 새로 오면 거기 든 붓질은 화면에서 지움
  const onSky = () => setStrokes(s => s.filter(x => x.seq > acked.current));
  return { strokes, setStrokes, pending, on, onSky };
}

type CmdIn = {
  c: Ctx;
  idle: boolean;
  hist: Hist;
  setBusy: (b: string) => void;
  done: (h: SkyHist) => void;
  setStrokes: (s: Stroke[]) => void;
  setMotionT: (t: number | null) => void;
};

/** 뒤쪽 하늘 명령: 되돌리기·다시 하기 · 이 장으로 자동 칠하기 · 하늘 움직임 재기(하는 동안 busy 글) */
function skyCommands({ c, idle, hist, setBusy, done, setStrokes, setMotionT }: CmdIn) {
  const step = (redo: boolean) => {
    if (!idle || !(redo ? hist.redo : hist.undo)) return;
    setBusy(redo ? t("다시 하는 중…", "Redoing…") : t("되돌리는 중…", "Undoing…"));
    skyUndo(redo)
      .then(done)
      .catch(e => c.toast(String(e)))
      .finally(() => setBusy(""));
  };
  const find = (n: number) => {
    setBusy(t(`${n + 1}번 장 보고 칠하는 중…`, `Painting from frame ${n + 1}…`));
    skyFind(n)
      .then(h => {
        setStrokes([]);
        done(h);
      })
      .catch(e => c.toast(String(e)))
      .finally(() => setBusy(""));
  };
  const measure = (n: number) => {
    setBusy(t(`${n + 1}번 장에서 하늘 움직임 재는 중…`, `Measuring sky motion on frame ${n + 1}…`));
    skyMotion(n)
      .then(h => {
        if (!h.measured)
          return c.toast(
            t(
              `${n + 1}번 장에선 하늘 움직임을 못 쟀어요. 별이 잘 보이는 장에서 다시 누르세요.`,
              `Couldn't measure sky motion on frame ${n + 1}. Try again on a frame with clear stars.`,
            ),
          );
        setMotionT(h.motion_t ?? null);
        c.skyChanged(h.edited);
      })
      .catch(e => c.toast(String(e)))
      .finally(() => setBusy(""));
  };
  return { step, find, measure };
}

/** 지금 쓰는 도구: 스페이스 = 손, ⌥ = 붓↔지우개 */
const nowTool = (base: Tool, hold: "space" | "alt" | null): Tool =>
  hold === "space" ? "hand" : hold === "alt" && base === "brush" ? "eraser" : hold === "alt" && base === "eraser" ? "brush" : base;

export function usePrepTools(c: Ctx) {
  const [tool, setTool] = useState<Tool>("hand");
  const [hold, setHold] = useState<"space" | "alt" | null>(null);
  const [hide, setHide] = useState(false); // O 누르는 동안 칠 숨김
  const [rad, setRad] = useState(RAD.def);
  const [busy, setBusy] = useState("");
  const [hist, setHist] = useState<Hist>({ undo: 0, redo: 0 });
  const [motionT, setMotionT] = useState<number | null>(null); // 하늘 움직임을 잰 장(sky_hold)
  const can = !!c.flk?.has_sky && val(c.A, c.D, "align") === "sky";
  const tools: Tool[] = can ? ["hand", "brush", "eraser", "box"] : ["hand", "box"];
  const base = tools.includes(tool) ? tool : "hand";
  const now = nowTool(base, hold);
  const done = (h: SkyHist) => {
    setHist({ undo: h.undo, redo: h.redo });
    c.skyChanged(h.edited);
  };
  const { strokes, setStrokes, pending, on, onSky } = useStrokes(now === "brush", done, c.toast);

  useEffect(() => {
    setHist({ undo: 0, redo: 0 });
    setStrokes([]);
    setMotionT(null);
    skyHist()
      .then(h => {
        setHist({ undo: h.undo, redo: h.redo });
        setMotionT(h.motion_t ?? null);
      })
      .catch(() => {}); // 새로고침 뒤 남은 되돌리기 수 — 못 받으면 0 에서 시작(붓질은 그대로 됨)
  }, [c.info?.path, setStrokes]);

  const idle = can && !busy && !pending;
  const { step, find, measure } = skyCommands({ c, idle, hist, setBusy, done, setStrokes, setMotionT });
  usePrepKeys(c.tab === "prep", { step, tools, setTool, setHold, setHide, setRad });

  const paint = can && (now === "brush" || now === "eraser") && !busy ? { r: rad, on } : undefined;
  const draw = drawStrokes(strokes);
  return { can, tools, tool: base, now, setTool, rad, setRad, hide, busy, hist, idle, step, find, paint, draw, onSky, motionT, measure };
}
type Tools = ReturnType<typeof usePrepTools>;

/** 그림 왼쪽 세로 도구 막대 */
export function ToolBar({ b }: { b: Tools }) {
  const btn = (k: keyof typeof ICON, tip: [string, string], on: boolean, click: () => void, off = false) => (
    <button key={k} className={"ptb" + (on ? " on" : "")} disabled={off} onClick={click}>
      <Icon k={k} />
      <span className="tip">
        {tip[0]} <b>{tip[1]}</b>
      </span>
    </button>
  );
  return (
    <div className="ptools">
      {b.tools.map(t => btn(t, NAME[t], b.now === t, () => b.setTool(t)))}
      {b.can && (
        <>
          <hr />
          {btn("undo", [t("되돌리기", "Undo"), `${CMD}Z`], false, () => b.step(false), !b.idle || !b.hist.undo)}
          {btn("redo", [t("다시 하기", "Redo"), `⇧${CMD}Z`], false, () => b.step(true), !b.idle || !b.hist.redo)}
        </>
      )}
    </div>
  );
}

export const toolHint = (tool: Tool) =>
  ({
    hand: t(`끌면 옮겨지고, ${ZOOM_HOW} 확대돼요`, `Drag to move, ${ZOOM_HOW} to zoom`),
    brush: t(
      `끌면 하늘로 칠해요. ${ALT} 키를 누르는 동안은 지우개가 되고, [ ] 로 크기를 바꿔요`,
      `Drag to paint sky. Hold ${ALT} to switch to the eraser. Use [ ] to change the size`,
    ),
    eraser: t(
      `끌면 하늘 칠을 지워 땅으로 바꿔요. ${ALT} 키를 누르는 동안은 붓이 되고, [ ] 로 크기를 바꿔요`,
      `Drag to erase sky paint and turn it into ground. Hold ${ALT} to switch to the brush. Use [ ] to change the size`,
    ),
    box: BOX_HINT,
  })[tool];

const SKY_INFO = (
  <>
    <div>{t("틀린 곳만 붓이나 지우개로 고쳐요.", "Fix only the wrong spots with the brush or eraser.")}</div>
    <div>
      <b>{t("자동으로 칠하기", "Auto paint")}</b>
      {t(
        "는 지금 보는 장으로 하늘을 다시 찾아요. 별이 잘 보이는 장에서 누르세요.",
        " finds the sky again from the current frame. Press it on a frame with clear stars.",
      )}
    </div>
    <div className="sub">
      {ALT} {t("붓과 지우개 바꾸기", "switch brush and eraser")} · [ ] {t("크기", "size")} · {CMD}Z {t("되돌리기", "undo")} · O {t("칠 숨김", "hide paint")}
    </div>
  </>
);

/** 하늘 움직임 한 번 재서 고정(sky_hold)일 때: 이 장으로 재기 */
function MotionMeasure({ c, b }: { c: Ctx; b: Tools }) {
  return (
    <>
      <button className="btn sm" style={{ marginTop: 8 }} disabled={!!b.busy} onClick={() => b.measure(c.t)}>
        {t("이 장으로 하늘 움직임 재기", "Measure sky motion on this frame")}
      </button>
      <div className="kl">
        {b.motionT !== null
          ? t(`${b.motionT + 1}번 장에서 잰 값으로 영상 내내 하늘을 옮겨요`, `Moves the sky for the whole video using the value from frame ${b.motionT + 1}`)
          : t(
              "별이 잘 보이고 구름 없는 장에서 누르세요. 안 누르면 완성본이 하늘을 찾은 장에서 스스로 재요",
              "Press it on a frame with clear stars and no clouds. If you don't, the final output measures it on the frame where it found the sky",
            )}
      </div>
    </>
  );
}

/** 2 정렬 탭 ② 하늘 확인(별 정렬일 때만, 자동 단추 하나) */
export function SkyStep({ c, b }: { c: Ctx; b: Tools }) {
  const flk = c.flk;
  const [ib, ibox] = useInfo(SKY_INFO, <SkyPic />, t("하늘 확인. 주황이 하늘이에요", "Check the sky. Orange is sky"));
  if (val(c.A, c.D, "align") !== "sky") return null;
  const head = (
    <h4>
      <b className="no">2</b>
      {t("하늘 확인하기", "Check the sky")}
      {ib}
    </h4>
  );
  if (!flk?.has_sky)
    return (
      <div className="step">
        {head}
        <div className="kl">{t("장이 적어서 하늘을 못 찾았어요. 움직임 정렬을 쓰세요.", "Too few frames to find the sky. Use Motion align.")}</div>
      </div>
    );
  const painting = b.tool === "brush" || b.tool === "eraser";
  return (
    <div className="step">
      {head}
      {ibox}
      <div className="kl">{t("주황이 하늘이에요. 틀린 곳만 붓이나 지우개로 고쳐요.", "Orange is sky. Fix only the wrong spots with the brush or eraser.")}</div>
      <button className="btn sm" style={{ marginTop: 8 }} disabled={!!b.busy} onClick={() => b.find(c.t)}>
        {t("자동으로 칠하기", "Auto paint")}
      </button>
      {painting && (
        <label className="kl" style={{ display: "flex", gap: 8, alignItems: "center" }}>
          {t("붓 크기", "Brush size")}{" "}
          <input type="range" style={{ flex: 1, minWidth: 0 }} min={RAD.min} max={RAD.max} value={b.rad} onChange={e => b.setRad(+e.target.value)} />{" "}
          <b>{b.rad}</b>
        </label>
      )}
      {(b.busy || c.skyEdited) && (
        <div className="kl" style={{ marginTop: 6 }}>
          {b.busy || t("고친 칠을 써요", "Using your edited paint")}
        </div>
      )}
      <KnobRow x={K.sky_hold} S={c.A} D={c.D} set={c.setA} lumaAuto={c.lumaAuto} />
      {val(c.A, c.D, "sky_hold") === true && <MotionMeasure c={c} b={b} />}
    </div>
  );
}
