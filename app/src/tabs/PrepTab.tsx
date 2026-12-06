// 2 정렬: 원본 + 겹쳐 보기 메뉴(하늘 지도·깜빡임 칸·노이즈 재는 곳), 아래 깜빡임 큰 그래프.
// 오른쪽 칸 = 처음 본 사람도 차례대로: ① 맞추는 방법 고르기 → ② 하늘 확인하기(별 정렬) → ③ 노이즈 크기 재기, 설명은 ⓘ.
import { memo, useEffect, useRef, useState } from "react";
import type { FlickerData, Info } from "../api";
import type { Ctx } from "../App";
import { FLK_DOWN_RGB, FLK_UP_RGB, OVS, SKY_RGB, SPOT_RGB, useOverlay, type Ov } from "../overlay";
import { Preview } from "../Preview";
import type { View } from "../previewTiles";
import { FlickerLine } from "../Timeline";
import { AlignKnobs, useInfo } from "../Knobs";
import { FlickerPic } from "../helppics";
import { NoiseCard, addBox, drawBoxes } from "../NoiseCard";
import { forPreview, val } from "../knobdefs";
import { SkyStep, ToolBar, toolHint, usePrepTools } from "../skybrush";
import { minutesLeft } from "../util";
import { t } from "../i18n";

const rgb = (c: readonly number[]) => `rgb(${c.join(",")})`;

/** 그림 오른쪽 위 범례(지금 겹쳐 보기에 맞춰) */
function Legend({ ov, hide }: { ov: Ov; hide: boolean }) {
  if (!hide && ov === "sky")
    return (
      <div className="ovlg">
        <span>
          <i style={{ background: rgb(SKY_RGB) }} />
          {t("하늘", "Sky")}
        </span>
        <span>
          <i className="ln" />
          {t("경계", "Edge")}
        </span>
        <span className="sub">{t("O 누르는 동안 숨김", "Hidden while O is held")}</span>
      </div>
    );
  if (ov === "noise")
    return (
      <div className="ovlg">
        <span>
          <i style={{ background: rgb(SPOT_RGB) }} />
          {t("자동으로 재는 곳", "Auto sample areas")}
        </span>
        <span>
          <i style={{ border: "2px solid var(--now)" }} />
          {t("직접 잰 곳", "Your sample areas")}
        </span>
      </div>
    );
  if (!hide && ov === "cells")
    return (
      <div className="ovlg">
        <span>
          <i style={{ background: rgb(FLK_UP_RGB) }} />
          {t("밝게 고침", "Brightened")}
        </span>
        <span>
          <i style={{ background: rgb(FLK_DOWN_RGB) }} />
          {t("어둡게 고침", "Darkened")}
        </span>
        <span className="sub">{t("숫자는 고친 양", "Numbers show the amount")}</span>
      </div>
    );
  return null;
}

/** 그림 위 줄: 겹쳐 보기 고르기 + 지금 장 */
function OverlayBar({ ov, setOv, skyOk, t: at, frames }: { ov: Ov; setOv: (o: Ov) => void; skyOk: boolean; t: number; frames: number }) {
  return (
    <div className="row">
      <span className="sub" style={{ fontWeight: 700 }}>
        {t("겹쳐 보기", "Overlay")}
      </span>
      <div className="seg">
        {OVS.map(([id, name]) => (
          <button key={id} className={ov === id ? "on" : ""} disabled={id === "sky" && !skyOk} onClick={() => setOv(id)}>
            {name}
          </button>
        ))}
      </div>
      <span className="sp" />
      <span className="sub">{t(`${at + 1} / ${frames}번 장`, `Frame ${at + 1} / ${frames}`)}</span>
    </div>
  );
}

/** 겹쳐 보기가 도구를 따라감: 붓 = 하늘 지도, 네모 = 노이즈 재는 곳, 별 정렬이 아니면 하늘 지도 끔 */
function useOvFollow(setOv: React.Dispatch<React.SetStateAction<Ov>>, painting: boolean, tool: string, skyAlign: boolean) {
  useEffect(() => {
    if (painting) setOv("sky");
  }, [painting, setOv]);
  // 네모 도구(직접 재기) = 자동으로 재는 곳을 보며 고르게
  useEffect(() => {
    if (tool === "box") setOv("noise");
  }, [tool, setOv]);
  useEffect(() => {
    if (!skyAlign) setOv(o => (o === "sky" ? "none" : o));
  }, [skyAlign, setOv]);
}

type Side = { c: Ctx; b: ReturnType<typeof usePrepTools>; skyAlign: boolean; ov: Ov; setOv: (o: Ov) => void };

/** 오른쪽 칸: ① 정렬 방법 → ② 하늘 확인(별 정렬) → ③ 노이즈 크기 */
function PrepSide({ c, b, skyAlign, ov, setOv }: Side) {
  return (
    <div className="card" style={{ overflowY: "auto" }}>
      <AlignKnobs S={c.A} D={c.D} set={c.setA} lumaAuto={c.lumaAuto} />
      {skyAlign && c.flk!.moves && (
        <div className="warnline">
          {t(
            "카메라가 움직이는 원본이에요. 별 정렬은 카메라가 가만있을 때만 맞아요. 움직임 정렬을 쓰세요.",
            "The camera moves in this source. Star align only works with a still camera. Use Motion align.",
          )}
        </div>
      )}
      <SkyStep c={c} b={b} />
      <div className="step">
        <NoiseCard
          c={c}
          shown={c.tab === "prep"}
          drawing={b.tool === "box"}
          setDrawing={d => b.setTool(d ? "box" : "hand")}
          show={() => setOv("noise")}
          showing={ov === "noise"}
          title={ib => (
            <h4>
              <b className="no">{skyAlign ? 3 : 2}</b>
              {t("노이즈 크기 재기", "Measure noise")}
              {ib}
            </h4>
          )}
        />
      </div>
    </div>
  );
}

export const PrepTab = memo(function PrepTab({ c }: { c: Ctx }) {
  const { info, flk } = c;
  const [ov, setOv] = useState<Ov>(flk?.has_sky ? "sky" : "cells");
  const [view, setView] = useState<View>({ z: 1, cx: (info?.width ?? 0) / 2, cy: (info?.height ?? 0) / 2 });
  const b = usePrepTools(c);
  const ovDraw = useOverlay(ov, c.t, info?.width ?? 0, info?.height ?? 0, flk, c.skyRev, c.toast, b.onSky, forPreview(c.A));
  const skyAlign = val(c.A, c.D, "align") === "sky";
  useOvFollow(setOv, !!b.paint, b.tool, skyAlign);
  if (!info || !flk) return null;
  // 겹쳐 보기 + 손으로 잰 네모(파랑)
  const draw = (ctx: CanvasRenderingContext2D, map: (x: number, y: number) => [number, number], s: number) => {
    if (!b.hide) ovDraw?.(ctx, map, s);
    if (!b.hide && ov === "sky") b.draw(ctx, map, s);
    drawBoxes(c, ctx, map);
  };
  return (
    <section className={"page" + (c.tab === "prep" ? " on" : "")} id="p-prep">
      <div className="pvwrap">
        <OverlayBar ov={ov} setOv={setOv} skyOk={flk.has_sky && skyAlign} t={c.t} frames={info.frames} />
        <div className="pvstage">
          <Preview
            iw={info.width}
            ih={info.height}
            t={c.t}
            panes={{ kind: "single", left: "orig", labels: [t("원본", "Source")] }}
            A={null}
            view={view}
            setView={setView}
            split={50}
            setSplit={() => {}}
            overlay={draw}
            onBox={b.now === "box" ? x => addBox(c, x) : undefined}
            full={c.fullRes && flk.fast > 1}
            paint={b.paint}
            hint={toolHint(b.now)}
          />
          {b.tools.length > 1 && <ToolBar b={b} />}
          <Legend ov={ov} hide={b.hide} />
        </div>
      </div>
      <PrepSide c={c} b={b} skyAlign={skyAlign} ov={ov} setOv={setOv} />
      <FlickerCard c={c} />
    </section>
  );
});

const FLK_INFO = (
  <>
    <div>{t("장마다 밝기를 재서 출렁임을 맞춰요.", "Measures each frame's brightness and evens out the swings.")}</div>
    <div>{t("미리 재 두면 완성본을 만들 때 다시 재지 않아요.", "If you measure ahead, it isn't measured again when making the final output.")}</div>
    <div className="sub">{t("세기는 섞기 탭의 '깜빡임' 서랍에서 정해요.", "Set the strength in the 'Flicker' drawer on the Blend tab.")}</div>
  </>
);

/** 장 사이 출렁임(이웃 장과의 밝기 차이 평균, %) */
const jump = (a: number[]) => {
  let s = 0;
  for (let i = 1; i < a.length; i++) s += Math.abs(Math.log(a[i] / a[i - 1]));
  return ((s / Math.max(1, a.length - 1)) * 100).toFixed(2);
};

/** 아래 칸: 깜빡임 재기(뭐 하는 곳인지 분명하게 + 처음부터 재는 단추). 첫 화면이 크지 않게 한 줄 머리 + 그래프는 접기·위 가장자리 끌어 높이 바꾸기 */
const GRAPH_H = 80,
  GRAPH_MIN = 40,
  GRAPH_MAX = 360;
/** 그래프 위 가장자리: 끌어서 높이 바꾸기 */
function GraphResize({ h, setH }: { h: number; setH: (h: number) => void }) {
  const rs = useRef<{ y: number; h: number } | null>(null);
  return (
    <div
      className="rsz"
      title={t("끌어서 높이 바꾸기", "Drag to resize")}
      onPointerDown={e => {
        e.currentTarget.setPointerCapture(e.pointerId);
        rs.current = { y: e.clientY, h };
      }}
      onPointerMove={e => {
        const r = rs.current;
        if (r) setH(Math.max(GRAPH_MIN, Math.min(GRAPH_MAX, r.h + r.y - e.clientY)));
      }}
      onPointerUp={() => {
        rs.current = null;
      }}
    />
  );
}

/** 머리 줄 가운데: 잰 결과 / 재는 중 + 그만두기 / 다 재기 단추 */
function FlickerStatus({ c, flk, info }: { c: Ctx; flk: FlickerData; info: Info }) {
  const { full } = c;
  const left = full ? minutesLeft(full) : null;
  if (flk.full) {
    const fixed = flk.means.map((m, i) => m * (flk.g[i] ?? 1));
    return (
      <span className="sub">
        {t("장 사이 밝기 차이: 원본 ", "Brightness change between frames: source ")}
        {jump(flk.means)}% → {t("맞춘 뒤", "after")} <b style={{ color: "var(--now)" }}>{jump(fixed)}%</b>
      </span>
    );
  }
  if (full)
    return (
      <>
        <span className="sub">
          {t(`재는 중 ${full.done}/${full.total}장`, `Measuring ${full.done}/${full.total} frames`)}
          {left !== null ? t(` · 약 ${Math.max(1, Math.round(left))}분 남음`, ` · about ${Math.max(1, Math.round(left))} min left`) : ""}
        </span>
        <button className="btn sm" onClick={c.stopScan}>
          {t("그만두기", "Cancel")}
        </button>
      </>
    );
  return (
    <>
      <button className="btn sm pri" onClick={c.scanAll}>
        {t(`${info.frames}장 다 재기`, `Measure all ${info.frames} frames`)}
      </button>
      <span className="sub">
        {t(
          "안 재도 완성본을 만들 때 저절로 재요. 미리 재면 그래프로 볼 수 있어요.",
          "If you skip this, it's measured automatically when making the final output. Measure ahead to see the graph.",
        )}
      </span>
    </>
  );
}

const GRAPH_LEGEND = (
  <div className="lg">
    <span>
      <i style={{ background: "var(--sub)" }} />
      {t("원본", "Source")}
    </span>
    <span>
      <i style={{ background: "var(--now)" }} />
      {t("맞춘 뒤", "After")}
    </span>
  </div>
);

function FlickerCard({ c }: { c: Ctx }) {
  const [ib, ibox] = useInfo(FLK_INFO, <FlickerPic />, t("깜빡임 재기. 장마다 밝기를 고르게 맞춰요", "Measure flicker. Evens out brightness across frames"));
  const [fold, setFold] = useState(false);
  const [h, setH] = useState(GRAPH_H);
  const { flk, info, full } = c;
  if (!flk || !info) return null;
  const graph = flk.full && !fold;
  return (
    <div className="card graph">
      {graph && <GraphResize h={h} setH={setH} />}
      <div className="row">
        <h4 style={{ margin: 0 }}>
          {t("깜빡임 재기", "Measure flicker")}
          {ib}
        </h4>
        <FlickerStatus c={c} flk={flk} info={info} />
        <span className="sp" />
        {graph && GRAPH_LEGEND}
        {flk.full && (
          <button className="btn sm" onClick={() => setFold(!fold)}>
            {fold ? t("▸ 그래프 펴기", "▸ Show graph") : t("▾ 그래프 접기", "▾ Hide graph")}
          </button>
        )}
      </div>
      {ibox}
      {full && !flk.full && (
        <div className="bar2">
          <i style={{ width: `${(full.done / Math.max(1, full.total)) * 100}%` }} />
        </div>
      )}
      {graph && <FlickerLine flk={flk} h={h} />}
    </div>
  );
}
