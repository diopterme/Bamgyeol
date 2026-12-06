// 노이즈 크기(정렬 탭): 자동 / 직접 재기(미리보기에 네모 끌기) + 저장·불러오기.
// 손으로 잰 값은 영상 전체에 고정(작업 줄에도 같이 감). 낮→밤처럼 밝기가 크게 바뀌는 영상이면 알림.
import { useEffect, useState } from "react";
import { invoke, openFile, saveFile, sigmaRow, type Box, type Profiles } from "./api";
import type { Ctx } from "./App";
import { forPreview, NB_MIN_BOX } from "./knobdefs";
import { useInfo } from "./Knobs";
import { NoisePic } from "./helppics";
import { t } from "./i18n";

const DAY_NIGHT = 4; // 장 평균 밝기 최대/최소가 이 배 넘으면 낮→밤 알림
export const BOX_HINT = t(
  `별 없는 평평한 하늘을 네모로 끌어 주세요. 네모는 ${NB_MIN_BOX}×${NB_MIN_BOX} 화소 이상이어야 해요`,
  `Drag a box over flat sky without stars. The box must be at least ${NB_MIN_BOX}×${NB_MIN_BOX} pixels`,
);

/** 손으로 잰 네모를 더해 다시 재고 미리보기에 고정 */
export async function measureBoxes(c: Ctx, boxes: Box[]): Promise<Profiles | null> {
  try {
    const p = await invoke<Profiles>("noise_profiles", { t: c.t, settings: forPreview(c.A), boxes: boxes.map(b => [b.x, b.y, b.w, b.h]) });
    if (boxes.length && p.box) {
      await invoke("noise_fix", { data: p.box });
      c.setNoise({ mode: "manual", data: p.box, boxes, from: "boxes" });
    }
    return p;
  } catch (e) {
    c.toast(String(e));
    return null;
  }
}

/** 미리보기에서 끈 네모 하나 더하기 */
export function addBox(c: Ctx, b: Box) {
  const boxes = c.noise.mode === "manual" ? c.noise.boxes : [];
  if (b.w < NB_MIN_BOX || b.h < NB_MIN_BOX)
    return c.toast(
      t(
        `네모가 너무 작아요. ${NB_MIN_BOX}×${NB_MIN_BOX} 화소 이상이어야 해요. 확대해서 그리거나 더 크게 끌어 주세요`,
        `The box is too small. It must be at least ${NB_MIN_BOX}×${NB_MIN_BOX} pixels. Zoom in to draw it, or drag a larger box`,
      ),
    );
  measureBoxes(c, [...boxes, b]).then(
    p => p && c.toast(t(`${boxes.length + 1}곳에서 쟀어요. 막대를 다시 그렸어요`, `Measured in ${boxes.length + 1} areas. Redrew the bars`)),
  );
}

/** 손으로 잰 네모(파랑)를 미리보기 위에 */
export function drawBoxes(c: Ctx, ctx: CanvasRenderingContext2D, map: (x: number, y: number) => [number, number]) {
  if (c.noise.mode !== "manual") return;
  ctx.save();
  ctx.strokeStyle = ctx.fillStyle = "#5b8def";
  ctx.lineWidth = 2;
  ctx.font = "700 11px 'Pretendard Variable', sans-serif";
  c.noise.boxes.forEach((b, i) => {
    const [x0, y0] = map(b.x, b.y),
      [x1, y1] = map(b.x + b.w, b.y + b.h);
    ctx.strokeRect(x0, y0, x1 - x0, y1 - y0);
    ctx.fillText(t(`잰 곳 ${i + 1}`, `Area ${i + 1}`), x0 + 2, y0 - 4);
  });
  ctx.restore();
}

// 한 문장, 네모 크기는 직접 재기 안내(BOX_HINT)로
const INFO = (
  <div>
    {t("앱이 고른 하늘(", "Measures in the sky the app picked (")}
    <span style={{ color: "var(--ok)", fontWeight: 600 }}>{t("초록 칸", "green cells")}</span>
    {t(")에서 재요. 결과가 이상하면 ", "). If the result looks wrong, use ")}
    <b>{t("직접 재기", "Measure by hand")}</b>
    {t("로 별 없는 하늘에 네모를 그려요.", " to draw boxes on sky without stars.")}
  </div>
);

type Manual = Extract<Ctx["noise"], { mode: "manual" }>;

/** 자동으로 돌리기 · 잰 값 저장 · 불러오기 */
function noiseActions(c: Ctx, manual: Manual | null, setDrawing: (d: boolean) => void) {
  const toAuto = async () => {
    await invoke("noise_fix", { data: null }).catch(e => c.toast(String(e)));
    c.setNoise({ mode: "auto" });
    setDrawing(false);
  };
  const save = async () => {
    if (!manual) return;
    const path = await saveFile(t("노이즈 기록.json", "noise profile.json"));
    if (!path) return;
    invoke("noise_write", { data: manual.data, meta: { source: c.info?.path ?? "" }, path })
      .then(() => c.toast(t("노이즈 기록을 저장했어요", "Saved the noise profile")))
      .catch(e => c.toast(String(e)));
  };
  const load = async () => {
    const path = await openFile();
    if (!path) return;
    try {
      const r = await invoke<{ data: number[] }>("noise_read", { path });
      await invoke("noise_fix", { data: r.data });
      c.setNoise({ mode: "manual", data: r.data, boxes: [], from: "file", name: path.split(/[\\/]/).pop() });
      c.toast(t("노이즈 기록을 불러왔어요. 영상 전체에 이 값을 써요", "Loaded the noise profile. Using these values for the whole video"));
    } catch (e) {
      c.toast(String(e));
    }
  };
  return { toAuto, save, load };
}

type CardProps = {
  c: Ctx;
  title: (info: React.ReactNode) => React.ReactNode;
  shown: boolean;
  drawing: boolean;
  setDrawing: (d: boolean) => void;
  show: () => void;
  showing: boolean;
};

/** 지금 쓰는 값(자동·직접 잰 값·불러온 기록) + 직접 재기·자동으로 + 어디서 재나 */
function NoiseState({
  manual,
  drawing,
  setDrawing,
  toAuto,
  show,
  showing,
}: Omit<CardProps, "c" | "title" | "shown"> & { manual: Manual | null; toAuto: () => void }) {
  return (
    <>
      <div className="row" style={{ flexWrap: "wrap" }}>
        <span className={"chip " + (manual ? "warn" : "ok")}>
          {manual
            ? manual.from === "file"
              ? `${t("불러온 기록", "Loaded profile")}${manual.name ? " · " + manual.name : ""}`
              : t(`직접 잰 값 (${manual.boxes.length}곳)`, `Measured by hand (${manual.boxes.length} areas)`)
            : t("자동", "Auto")}
        </span>
        <span className="sp" />
        <button className={"btn sm" + (drawing ? " go" : "")} onClick={() => setDrawing(!drawing)}>
          {drawing ? t("다 쟀어요", "Done") : t("직접 재기", "Measure by hand")}
        </button>
        {manual && (
          <button className="btn sm" onClick={toAuto}>
            {t("자동으로", "Back to auto")}
          </button>
        )}
      </div>
      <div className="kl">
        {manual?.from === "boxes" ? (
          t("파란 네모에서 재요", "Measured in the blue boxes")
        ) : manual ? (
          t("불러온 기록을 써요", "Using the loaded profile")
        ) : (
          <>
            {t("", "Measured in the ")}
            <b style={{ color: "var(--ok)" }}>{t("초록 칸", "green cells")}</b>
            {t("에서 재요", "")}
          </>
        )}
        {!showing && !manual && (
          <>
            {" · " /* 한 글자 덩어리로(나눠 쓰면 글자 사이가 미세하게 달라짐) */}
            <button className="lnk" onClick={show}>
              {t("그림에 보기", "Show on image")}
            </button>
          </>
        )}
      </div>
    </>
  );
}

/** 노이즈 크기 칸. title = 칸 제목(정렬 탭은 단계 머리, 섞기 탭은 손잡이 이름), shown = 이 칸이 보이는 탭인가 */
export function NoiseCard({ c, title, shown, drawing, setDrawing, show, showing }: CardProps) {
  const [prof, setProf] = useState<Profiles | null>(null);
  const [ib, ibox] = useInfo(INFO, <NoisePic />, t("노이즈 크기로 얼마나 지울지 정해요", "Noise size decides how much to remove"));
  const manual = c.noise.mode === "manual" ? c.noise : null;
  const bars = drawing || !!manual;
  const previewKey = JSON.stringify(forPreview(c.A)); // 겹칠 장 수 등 미리보기 설정이 바뀌면 다시 잼
  useEffect(() => {
    // 막대의 자동 값(지금 장) — 막대가 보일 때만(안 보일 때 재면 미리보기와 계산 차례를 다툼)
    if (shown && bars) measureBoxes(c, []).then(setProf);
  }, [c.t, c.info?.path, shown, bars, previewKey]); // eslint-disable-line react-hooks/exhaustive-deps -- c 는 렌더마다 새 객체, 재는 값은 지금 장·원본·미리보기 설정(previewKey)으로만 정해짐

  const { toAuto, save, load } = noiseActions(c, manual, setDrawing);
  const means = c.flk?.means ?? [];
  const dayNight = means.length > 1 && Math.max(...means) / Math.max(1e-6, Math.min(...means)) > DAY_NIGHT;
  return (
    <>
      {title(ib)}
      {ibox}
      <NoiseState manual={manual} drawing={drawing} setDrawing={setDrawing} toAuto={toAuto} show={show} showing={showing} />
      {drawing && (
        <div className="kl">
          <b>{t("그림에서", "On the image:")}</b> {BOX_HINT}
        </div>
      )}
      {bars && prof && (
        <>
          <Bars prof={prof} manual={manual?.data ?? null} />
          <div className="kl">{t("초록은 자동, 파랑은 직접 잰 값", "Green is auto, blue is measured by hand")}</div>
        </>
      )}
      <div className="row">
        <button className="lnk" disabled={!manual} onClick={save}>
          {t("잰 값 저장", "Save values")}
        </button>
        <button className="lnk" onClick={load}>
          {t("불러오기", "Load")}
        </button>
      </div>
      {manual && (
        <div className="warnline">
          {t("영상 전체에 이 값을 써요.", "Using these values for the whole video.")}
          {dayNight
            ? t(
                " 낮에서 밤으로 바뀌는 영상이라 어두운 곳이나 밝은 곳 값이 어긋날 수 있어요.",
                " This video goes from day to night, so values for dark or bright areas may be off.",
              )
            : ""}
        </div>
      )}
    </>
  );
}

function Bars({ prof, manual }: { prof: Profiles; manual: number[] | null }) {
  const a = sigmaRow(prof.auto, prof.nb, prof.bins, 0, 0);
  const m = manual ? sigmaRow(manual, prof.nb, prof.bins, 0, 0) : null;
  const max = Math.max(...a, ...(m ?? [])) || 1;
  const n = a.length,
    W = 300,
    H = 110,
    bw = W / n;
  return (
    <svg className="nbars" viewBox={`0 0 ${W} ${H + 14}`}>
      {a.map((v, i) => (
        <rect key={"a" + i} x={i * bw + 1} y={H - (v / max) * (H - 4)} width={m ? bw / 2 - 1 : bw - 2} height={(v / max) * (H - 4)} rx="1.5" fill="var(--ok)" />
      ))}
      {m?.map((v, i) => (
        <rect key={"m" + i} x={i * bw + bw / 2} y={H - (v / max) * (H - 4)} width={bw / 2 - 1} height={(v / max) * (H - 4)} rx="1.5" fill="var(--now)" />
      ))}
      <text x="2" y={H + 12} fontSize="10" fill="var(--sub)">
        {t("어두운 곳", "Dark")}
      </text>
      <text x={W - 2} y={H + 12} fontSize="10" fill="var(--sub)" textAnchor="end">
        {t("밝은 곳", "Bright")}
      </text>
    </svg>
  );
}
