// 장면 줄: 깜빡임 얇은 선 + 장 그림 띠 + 지금 장(파랑) + 겹치는 장(주황)·색만 섞는 장(점선)
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { drawThumb, type FlickerData, type Thumbs } from "./api";
import type { Ctx } from "./App";
import { minutesLeft } from "./util";
import { t as tr } from "./i18n";

/** 전체 밝기를 아직 안 훑었을 때 그래프 자리: "밝기 먼저 훑기" 버튼 / 훑는 중이면 진행 */
export function ScanAll({ c }: { c: Ctx }) {
  const f = c.full;
  if (!c.flk || c.flk.full) return null;
  if (f) {
    const left = minutesLeft(f);
    return (
      <div className="scanall">
        <span>
          {tr(
            `깜빡임 재는 중 ${f.done}/${f.total}장${left !== null ? `, 남은 시간 약 ${Math.max(1, Math.round(left))}분` : ""}. 끝나면 그래프가 생기고 미리보기를 다시 그려요.`,
            `Measuring flicker ${f.done}/${f.total} frames${left !== null ? `, about ${Math.max(1, Math.round(left))} min left` : ""}. When it's done, the graph appears and the preview redraws.`,
          )}
        </span>
        <button className="btn sm" onClick={c.stopScan}>
          {tr("그만두기", "Cancel")}
        </button>
        <i style={{ width: `${(f.done / Math.max(1, f.total)) * 100}%` }} />
      </div>
    );
  }
  return (
    <div className="scanall">
      <span>
        {tr(
          "깜빡임을 아직 안 쟀어요. 지금 미리보기는 보는 장 근처만 재서 밝기를 맞춰요. 그래서 완성본과 조금 다를 수 있어요.",
          "Flicker isn't measured yet. The preview only measures frames near the one you're viewing to match brightness, so it may differ a little from the final output.",
        )}
      </span>
      <button className="btn sm" onClick={c.scanAll}>
        {tr("깜빡임 재기", "Measure flicker")} <span className="cnt">{tr(`${c.info?.frames ?? 0}장`, `${c.info?.frames ?? 0} frames`)}</span>
      </button>
    </div>
  );
}

export function FlickerLine({ flk, h = 26, cls = "" }: { flk: FlickerData; h?: number; cls?: string }) {
  const n = flk.means.length;
  if (n < 2) return null;
  const fixed = flk.means.map((m, i) => m * (flk.g[i] ?? 1));
  const all = [...flk.means, ...fixed].filter(Number.isFinite);
  const lo = Math.min(...all),
    hi = Math.max(...all),
    span = hi - lo || 1;
  const pts = (a: number[]) => a.map((v, i) => `${((i / (n - 1)) * 1000).toFixed(1)},${(h - ((v - lo) / span) * (h - 2) - 1).toFixed(1)}`).join(" ");
  return (
    <svg className={cls} viewBox={`0 0 1000 ${h}`} preserveAspectRatio="none" style={{ width: "100%", height: h, display: "block" }}>
      <polyline points={pts(flk.means)} fill="none" style={{ stroke: "var(--sub)" }} strokeWidth="1" vectorEffect="non-scaling-stroke" />
      <polyline points={pts(fixed)} fill="none" stroke="var(--now)" strokeWidth="2" vectorEffect="non-scaling-stroke" />
    </svg>
  );
}

const STRIP_H = 66; // 장 그림 띠 높이(css px)

/** 장 그림 띠: 칸마다 칸 가운데 장에 가장 가까운 그림 */
function useStrip(box: React.RefObject<HTMLDivElement | null>, th: Thumbs | null, n: number) {
  const cv = useRef<HTMLCanvasElement>(null);
  const [w, setW] = useState(0);
  useLayoutEffect(() => {
    const ro = new ResizeObserver(() => setW(box.current!.clientWidth));
    ro.observe(box.current!);
    return () => ro.disconnect();
  }, [box]);
  useEffect(() => {
    const el = cv.current;
    if (!el || !th || !th.n || !w) return;
    const dpr = window.devicePixelRatio || 1;
    el.width = w * dpr;
    el.height = STRIP_H * dpr;
    const ctx = el.getContext("2d")!;
    ctx.scale(dpr, dpr);
    const cw = (STRIP_H * th.tw) / th.th,
      cells = Math.max(1, Math.ceil(w / cw));
    for (let i = 0; i < cells; i++) {
      const k = ((i + 0.5) / cells) * n;
      let best = 0;
      for (let j = 1; j < th.ks.length; j++) if (Math.abs(th.ks[j] - k) < Math.abs(th.ks[best] - k)) best = j;
      drawThumb(ctx, th, best, i * (w / cells), 0, w / cells + 0.5, STRIP_H);
    }
  }, [th, w, n]);
  return cv;
}

/** 지금 장 앞뒤 7장 번호(겹치는 장·색만 섞는 장 표시), 누르면 그 장으로 */
function Near({ n, t, setT, win, chroma }: { n: number; t: number; setT: (t: number) => void; win: number; chroma: number }) {
  const half = (win - 1) / 2,
    ch = chroma ? (chroma - 1) / 2 : 0;
  return (
    <div className="near">
      {Array.from({ length: 15 }, (_, j) => j - 7).map(i => {
        const f = t + i;
        const cls = i === 0 ? "c" : Math.abs(i) <= half ? "w" : Math.abs(i) <= ch ? "cw" : "";
        return (
          <i key={i} className={cls} onClick={() => f >= 0 && f < n && setT(f)} style={{ cursor: "pointer" }}>
            {f >= 0 && f < n ? f + 1 : ""}
          </i>
        );
      })}
    </div>
  );
}

type TimelineProps = {
  n: number;
  t: number;
  setT: (t: number) => void;
  th: Thumbs | null;
  flk: FlickerData;
  win: number;
  chroma: number;
  range: [number, number];
  setRange: (start: number) => void; // 시험 구간 [시작, 장 수]
};

export function Timeline({ n, t, setT, th, flk, win, chroma, range, setRange }: TimelineProps) {
  const dragR = useRef<null | { x: number; s: number }>(null);
  const box = useRef<HTMLDivElement>(null);
  const cv = useStrip(box, th, n);
  const at = (x: number) => {
    const r = box.current!.getBoundingClientRect();
    setT(Math.max(0, Math.min(n - 1, Math.round(((x - r.left) / r.width) * (n - 1)))));
  };
  return (
    <>
      <FlickerLine flk={flk} />
      <div
        className="strip"
        ref={box}
        onPointerDown={e => {
          box.current!.setPointerCapture(e.pointerId);
          if ((e.target as HTMLElement).closest(".rng")) dragR.current = { x: e.clientX, s: range[0] };
          else at(e.clientX);
        }}
        onPointerMove={e => {
          if (!e.buttons) return;
          const d = dragR.current;
          if (!d) return at(e.clientX);
          const wpx = box.current!.clientWidth;
          setRange(Math.max(0, Math.min(n - range[1], Math.round(d.s + ((e.clientX - d.x) / wpx) * n))));
        }}
        onPointerUp={() => {
          dragR.current = null;
        }}
      >
        <canvas ref={cv} />
        <div className="rng" style={{ left: `${(range[0] / n) * 100}%`, width: `${(range[1] / n) * 100}%` }}>
          <b>{tr(`시험 구간 ${range[1]}장`, `Test range ${range[1]} frames`)}</b>
        </div>
        <div className="ph" style={{ left: `${(t / Math.max(1, n - 1)) * 100}%` }} />
      </div>
      <Near n={n} t={t} setT={setT} win={win} chroma={chroma} />
    </>
  );
}
