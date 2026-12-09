// 손잡이 칸: 굵은 막대(숫자 안) · 고르기 · 켬/끔 · 자동. 조정 칸 = 결과 기준 서랍, 서랍마다 앞 손잡이 + "세부 N개 더 보기".
import { useRef, useState, type ReactNode } from "react";
import type { Settings } from "./api";
import { InfoCard } from "./InfoCard";
import { alignCh } from "./helpmatch";
import { Story } from "./helppics";
import { SCENE_H } from "./helpscene";
import { KNOB_HELP } from "./helpknobs";
import { t } from "./i18n";
import { GROUPS, K, KNOBS, isChanged, toEngine, toUi, val, type Defaults, type Knob } from "./knobdefs";

const clamp = (v: number, a: number, b: number) => Math.min(b, Math.max(a, v));

type BarProps = { min: number; max: number; st: number; value: number; label: string; onChange: (v: number) => void; disabled?: boolean };

/** 굵은 막대: 끌거나 누르면 값, 방향키로 한 칸씩. 값 글자는 막대 안 */
export function Bar({ min, max, st, value, label, onChange, disabled }: BarProps) {
  const el = useRef<HTMLDivElement>(null);
  const snap = (v: number) => clamp(+(Math.round((v - min) / st) * st + min).toFixed(6), min, max);
  const at = (x: number) => {
    const r = el.current!.getBoundingClientRect();
    onChange(snap(min + ((x - r.left) / r.width) * (max - min)));
  };
  const p = ((value - min) / (max - min)) * 100;
  return (
    <div
      ref={el}
      className={"fat" + (disabled ? " dis" : "")}
      tabIndex={disabled ? -1 : 0}
      role="slider"
      aria-valuemin={min}
      aria-valuemax={max}
      aria-valuenow={value}
      aria-valuetext={label}
      onPointerDown={e => {
        if (disabled) return;
        el.current!.setPointerCapture(e.pointerId);
        at(e.clientX);
      }}
      onPointerMove={e => {
        if (!disabled && e.buttons) at(e.clientX);
      }}
      onKeyDown={e => {
        if (disabled) return;
        const d = e.key === "ArrowRight" || e.key === "ArrowUp" ? 1 : e.key === "ArrowLeft" || e.key === "ArrowDown" ? -1 : 0;
        if (d) {
          e.preventDefault();
          onChange(snap(value + d * st));
        }
      }}
    >
      <i style={{ width: clamp(p, 0, 100) + "%" }} />
      <b>{label}</b>
    </div>
  );
}

export function Seg<T>({ items, value, onChange, disabled }: { items: [string, T][]; value: T; onChange: (v: T) => void; disabled?: boolean }) {
  return (
    <div className="seg">
      {items.map(([n, v]) => (
        <button key={n} className={JSON.stringify(v) === JSON.stringify(value) ? "on" : ""} disabled={disabled} onClick={() => onChange(v)}>
          {n}
        </button>
      ))}
    </div>
  );
}

export const Toggle = ({ on, onClick, disabled }: { on: boolean; onClick: () => void; disabled?: boolean }) => (
  <button className={"tg" + (on ? " on" : "")} disabled={disabled} onClick={onClick} aria-pressed={on} />
);

/** 겹칠 장 수 그림: 가운데 1장 + 앞뒤 칸, 색만 섞는 장은 점선 */
export function WindowBox({ win, chroma }: { win: number; chroma: number }) {
  const half = (win - 1) / 2,
    ch = chroma ? (chroma - 1) / 2 : 0;
  return (
    <div className="wbox">
      {Array.from({ length: 15 }, (_, j) => j - 7).map(i => (
        <i key={i} className={i === 0 ? "c" : Math.abs(i) <= half ? "w" : Math.abs(i) <= ch ? "cw" : ""} />
      ))}
      <span>{t(`가운데 1장과 앞뒤 ${half}장씩`, `Center frame plus ${half} on each side`)}</span>
    </div>
  );
}

/** ⓘ 설명: 누르면 떠 있는 카드 + 움직이는 그림. [이름 옆 단추, 카드(어디 두든 화면 위에 뜸)] */
export function useInfo(text: ReactNode, pic?: ReactNode, title?: string) {
  const [btnEl, setBtnEl] = useState<HTMLElement | null>(null);
  if (!text && !pic) return [null, null] as const;
  const btn = (
    <button
      className={"ibtn" + (btnEl ? " on" : "")}
      title={t("설명 보기", "Show help")}
      aria-expanded={!!btnEl}
      onClick={e => {
        e.stopPropagation();
        const b = e.currentTarget;
        setBtnEl(o => (o ? null : b));
      }}
    >
      i
    </button>
  );
  return [
    btn,
    btnEl ? (
      <InfoCard btn={btnEl} pic={pic} title={title} onClose={() => setBtnEl(null)}>
        {text}
      </InfoCard>
    ) : null,
  ] as const;
}

/** ⓘ 단추 + 카드를 그 자리에(도구 칸·장면 줄처럼 손잡이가 아닌 곳) */
export function Info({ title, pic, children }: { title: string; pic: ReactNode; children?: ReactNode }) {
  const [ib, ibox] = useInfo(children, pic, title);
  return (
    <>
      {ib}
      {ibox}
    </>
  );
}

/** 고르기 손잡이 설명: 고를 것마다 한 줄 */
const segInfo = (x: Knob): ReactNode =>
  x.lv && x.o ? (
    <>
      {x.o.map(([n, v]) => (
        <div key={n}>
          <b>{n}</b>. {x.lv!(v)}
        </div>
      ))}
      {x.l && <div>{x.l}</div>}
    </>
  ) : (
    x.l
  );

type RowProps = { x: Knob; S: Settings; D: Defaults; set: (k: string, v: unknown) => void; lumaAuto: number };

/** 고른 정렬·섞기 짝에 안 쓰이는 짝 손잡이는 숨김(흐린 줄도 없이) */
const hiddenPair = (x: Knob, S: Settings, D: Defaults) => !!x.pair && !!x.when && !x.when[0](k => val(S, D, k));

const OFF_STYLE = { color: "var(--sub)", fontWeight: 600 }; // 켬/끔 글자

type CtlIn = RowProps & { v: unknown; f: (v: number) => string; lastOn: number | null; setLastOn: (u: number) => void };
type Ctl = { head?: ReactNode; ctl?: ReactNode };

/** 손잡이 종류마다: 이름 줄 오른쪽(head) + 몸(ctl) */
const CONTROLS: Record<Knob["t"], (p: CtlIn) => Ctl> = {
  seg: ({ x, v, set }) => ({ ctl: <Seg items={x.o!} value={v} onChange={nv => set(x.k, nv)} /> }),
  sw: ({ x, v, set }) => {
    const [off, on] = x.vals ?? [false, true];
    const isOn = v === on;
    return {
      head: (
        <>
          <span className="kv" style={OFF_STYLE}>
            {isOn ? t("켬", "On") : t("끔", "Off")}
          </span>
          <Toggle on={isOn} onClick={() => set(x.k, isOn ? off : on)} />
        </>
      ),
    };
  },
  sl: ({ x, v, set, f }) => {
    const u = toUi(x, v as number);
    return { ctl: <Bar min={x.min!} max={x.max!} st={x.st!} value={u} label={f(u)} onChange={nv => set(x.k, toEngine(x, nv))} /> };
  },
  swsl: ({ x, v, set, f, lastOn, setLastOn }) => {
    const isOn = v !== x.off;
    const u = toUi(x, v as number);
    const flip = () => {
      if (isOn) {
        setLastOn(u);
        set(x.k, x.off);
      } else set(x.k, toEngine(x, lastOn ?? x.on!));
    };
    return {
      head: (
        <>
          {!isOn && (
            <span className="kv" style={OFF_STYLE}>
              {t("끔", "Off")}
            </span>
          )}
          <Toggle on={isOn} onClick={flip} />
        </>
      ),
      ctl: isOn ? <Bar min={x.min!} max={x.max!} st={x.st!} value={u} label={f(u)} onChange={nv => set(x.k, toEngine(x, nv))} /> : null,
    };
  },
  auto: ({ x, v, S, D, set, f, lumaAuto }) => {
    const auto = !isChanged(S, x.k);
    const av = x.autoOf ? x.autoOf(k => val(S, D, k)) : lumaAuto;
    const u = auto ? av : (v as number);
    return {
      head: (
        <button className={"chk" + (auto ? " on" : "")} onClick={() => set(x.k, auto ? av : undefined)}>
          {t("자동", "Auto")}
        </button>
      ),
      ctl: (
        <Bar
          min={x.min!}
          max={x.max!}
          st={x.st!}
          value={u}
          label={auto ? `${t("자동", "Auto")} (${f(u)})` : f(u)}
          disabled={auto}
          onChange={nv => set(x.k, nv)}
        />
      ),
    };
  },
  tri: ({ x, v, set, f }) => {
    const arr = v as number[];
    return {
      ctl: [t("고운", "Fine"), t("중간", "Medium"), t("굵은", "Coarse")].map((nm, j) => (
        <div className="tri" key={nm}>
          <span>{nm}</span>
          <Bar
            min={x.min!}
            max={x.max!}
            st={x.st!}
            value={arr[j]}
            label={f(arr[j])}
            onChange={nv =>
              set(
                x.k,
                arr.map((a, i) => (i === j ? nv : a)),
              )
            }
          />
        </div>
      )),
    };
  },
};

export function KnobRow(p: RowProps) {
  const { x, S, D, set } = p;
  const [lastOn, setLastOn] = useState<number | null>(null);
  const h = KNOB_HELP[x.k];
  const [ib, ibox] = useInfo(h ? h.text : segInfo(x), h?.pic, h?.title);
  const v = val(S, D, x.k);
  const chg = isChanged(S, x.k) ? " chg" : "";
  // 이름 두 번 = 이 손잡이만 기본값
  const name = (
    <span
      className="kname"
      title={t("이름을 두 번 누르면 기본값으로 돌아가요", "Double-click the name to reset to default")}
      onDoubleClick={() => set(x.k, undefined)}
    >
      {x.n}
      {x.cost && <span className="chip t">{x.cost}</span>}
      {x.final && <span className="chip f">{t("완성본만", "Final only")}</span>}
      {ib}
    </span>
  );
  if (hiddenPair(x, S, D)) return null;
  // 지금 상관없는 손잡이: 자리는 지키고 흐린 한 줄 + 이유
  if (x.when && !x.when[0](k => val(S, D, k)))
    return (
      <div className={"kn dim" + chg} data-row={x.k}>
        <div className="kh">
          {name}
          <span className="why">{x.when[1]}</span>
        </div>
        {ibox}
      </div>
    );
  const { head = null, ctl = null } = CONTROLS[x.t]({ ...p, v, f: x.f ?? String, lastOn, setLastOn });
  return (
    <div className={"kn" + chg} data-row={x.k}>
      <div className="kh">
        {name}
        {head}
      </div>
      {ibox}
      {ctl && <div className="kc">{ctl}</div>}
      {x.k === "window" && <WindowBox win={v as number} chroma={val(S, D, "chroma_window") as number} />}
    </div>
  );
}

const ALIGN_INFO = (
  <>
    <div>
      {t("카메라가 가만있으면 ", "If the camera is still, choose ")}
      <b>{t("별 정렬", "Star align")}</b>
      {t("을 골라요.", ".")}
    </div>
    <div>
      {t("구름, 나무, 카메라가 움직이면 ", "If clouds, trees or the camera move, choose ")}
      <b>{t("움직임 정렬", "Motion align")}</b>
      {t("을 골라요. 조금 느려요.", ". A bit slower.")}
    </div>
  </>
);

/** 세부 맨 위 "정렬 안 함" 켬/끔(끄면 그 전 방식으로) */
function AlignNone({ none, onClick }: { none: boolean; onClick: () => void }) {
  return (
    <div className="kn" data-row="align_none">
      <div className="kh">
        <span className="kname">{t("정렬 안 함", "No alignment")}</span>
        <span className="kv" style={OFF_STYLE}>
          {none ? t("켬", "On") : t("끔", "Off")}
        </span>
        <Toggle on={none} onClick={onClick} />
      </div>
      <div className="kl">{t("맞추지 않고 그대로 겹쳐요. 별이 돌면 흐려져요", "Stacks without aligning. Stars blur as they turn")}</div>
    </div>
  );
}

/** 2 정렬 탭 ① 맞추는 방법: 정렬 방식 + 세부(정렬 안 함 · 움직임 정렬 손잡이) */
export function AlignKnobs({ S, D, set, lumaAuto }: Omit<RowProps, "x">) {
  const [more, setMore] = useState(false);
  const [last, setLast] = useState<unknown>("sky"); // 정렬 안 함을 끄면 돌아갈 방식
  const [ib, ibox] = useInfo(ALIGN_INFO, <Story chapters={alignCh} h={SCENE_H} />, t("정렬은 겹칠 장을 서로 맞춰요", "Alignment lines up the frames to stack"));
  const a = val(S, D, "align");
  const none = a === "none";
  // 하늘 움직임은 ② 하늘 확인 칸에 재기 단추와 같이(SkyStep)
  const detail = KNOBS.filter(x => x.g === "align" && !x.easy && x.k !== "sky_hold" && !hiddenPair(x, S, D));
  const flipNone = () => {
    if (none) set("align", last);
    else {
      setLast(a);
      set("align", "none");
    }
  };
  return (
    <div className="step">
      <h4>
        <b className="no">1</b>
        {t("정렬 방법 고르기", "Choose alignment")}
        {ib}
      </h4>
      {ibox}
      <div className={"kn" + (isChanged(S, "align") ? " chg" : "")} data-row="align">
        <div className="kc">
          <Seg items={K.align.o!} value={none ? null : a} disabled={none} onChange={v => set("align", v)} />
        </div>
        <div className="kl">{none ? t("정렬 안 함(세부에서 켬)", "No alignment (turned on in details)") : K.align.lv!(a)}</div>
      </div>
      <button className="mb" onClick={() => setMore(!more)}>
        {more ? "▾" : "▸"} {t(`세부 ${detail.length + 1}개`, `${detail.length + 1} details`)}
      </button>
      {more && (
        <div className="more">
          <AlignNone none={none} onClick={flipNone} />
          {detail.map(x => (
            <KnobRow key={x.k} x={x} S={S} D={D} set={set} lumaAuto={lumaAuto} />
          ))}
        </div>
      )}
    </div>
  );
}

const KIND_INFO = (
  <>
    <div>
      <b>{t("노이즈 지우기", "Remove noise")}</b>
      {t("는 노이즈만 지운 영상이나 사진을 만들어요.", " makes a video or photos with only the noise removed.")}
    </div>
    <div>
      <b>{t("별 궤적", "Star trails")}</b>
      {t(
        "은 별이 지나간 자리를 선으로 남겨요. 노이즈를 지운 결과를 처음부터 쌓아 만들어요. 완성본과 궤적이 같이 나와요.",
        " leaves lines where the stars passed. Builds up the noise-free result from the start. You get both the final output and the trails.",
      )}
    </div>
  </>
);

type TrailProps = {
  trails: null | "all" | number;
  trailN: number;
  set: (t: null | "all" | number, n?: number) => void;
  photo: boolean;
  gap: boolean;
  setGap: (v: boolean) => void;
};

/** 궤적 꼬리 길이: 전부 / 최근 N장 */
function TrailTail({ trails, trailN, set }: Pick<TrailProps, "trails" | "trailN" | "set">) {
  return (
    <Kn
      name={t("궤적 꼬리 길이", "Trail length")}
      info={t(
        "영상이면 둘 중에 골라요. 전부는 처음부터 궤적을 다 남겨요. 최근 N장은 지나간 궤적이 N장 동안 서서히 사라져요. 사진 한 장 결과는 늘 전부 쌓아요.",
        "For video, pick one. All keeps every trail from the start. Last N frames fades past trails over N frames. A single still result always stacks everything.",
      )}
    >
      <div className="kc">
        <Seg
          items={[
            [t("전부", "All"), "all"],
            [t("최근 N장", "Last N frames"), "n"],
          ]}
          value={trails === "all" ? "all" : "n"}
          onChange={v => set(v === "all" ? "all" : trailN)}
        />
      </div>
      {trails !== "all" && (
        <div className="kc">
          <Bar min={5} max={300} st={5} value={trailN} label={t(`최근 ${trailN}장`, `Last ${trailN} frames`)} onChange={n => set(n, n)} />
        </div>
      )}
    </Kn>
  );
}

/** 결과 종류·궤적 꼬리 길이(쉬운 손잡이). 엔진 설정이 아니라 작업 옵션(vn-render --trails·--trails-gap) */
export function TrailKnobs({ trails, trailN, set, photo, gap, setGap }: TrailProps) {
  const kind = trails !== null ? "trails" : "clean";
  const items: [string, string][] = [
    [t("노이즈 지우기", "Remove noise"), "clean"],
    [t("별 궤적", "Star trails"), "trails"],
  ];
  return (
    <>
      <Kn name={t("결과 종류", "Result type")} info={KIND_INFO}>
        <div className="kc">
          <Seg items={items} value={kind} onChange={v => set(v === "trails" ? "all" : null)} />
        </div>
      </Kn>
      {kind === "trails" && <TrailTail trails={trails} trailN={trailN} set={set} />}
      {kind === "trails" && photo && (
        <Kn
          name={t("끊긴 궤적 잇기", "Join broken trails")}
          info={t(
            "사진 사이 빈 시간 때문에 점선처럼 끊긴 별 궤적을 이어요. 하늘만 잇고 땅 불빛은 그대로 둬요. 카메라가 움직이는 묶음은 잇지 않아요.",
            "Joins star trails broken into dashes by the gaps between photos. Joins only the sky and leaves ground lights as they are. Sequences with camera movement are not joined.",
          )}
          head={
            <>
              <span className="kv" style={OFF_STYLE}>
                {gap ? t("켬", "On") : t("끔", "Off")}
              </span>
              <Toggle on={gap} onClick={() => setGap(!gap)} />
            </>
          }
        />
      )}
    </>
  );
}

/** 손잡이 한 줄(이름 + ⓘ + 머리 단추 + 몸) */
function Kn({ name, info, head, children }: { name: string; info: ReactNode; head?: ReactNode; children?: ReactNode }) {
  const [ib, ibox] = useInfo(info);
  return (
    <div className="kn">
      <div className="kh">
        <span className="kname">
          {name}
          {ib}
        </span>
        {head}
      </div>
      {ibox}
      {children}
    </div>
  );
}

/** 접힌 서랍 머리 한 줄: 앞 손잡이 지금 값 */
function drawerSum(rows: Knob[], S: Settings, D: Defaults) {
  const bits = rows.flatMap(x =>
    x.t === "auto"
      ? [`${t("다듬기", "Smoothing")} ${isChanged(S, x.k) ? (val(S, D, x.k) as number).toFixed(1) : t("자동", "auto")}`]
      : x.sm
        ? [x.sm(val(S, D, x.k))]
        : [],
  );
  return bits.join(" · ") || (rows.some(x => isChanged(S, x.k)) ? "" : t("모두 기본값", "All default"));
}

/** 세부 무리 제목은 무리가 바뀌는 줄 위에만 */
function subHeads(rows: Knob[]) {
  let sub: string | undefined;
  return rows.map(x => {
    const head = !!x.sub && x.sub !== sub;
    sub = x.sub ?? sub;
    return head;
  });
}

/** 서랍 "세부 N개" 펼침 */
function DrawerMore({ detail, ...row }: Omit<RowProps, "x"> & { detail: Knob[] }) {
  const heads = subHeads(detail);
  return (
    <div className="more">
      {detail.map((x, i) => (
        <div key={x.k}>
          {heads[i] ? <div className="subh">{t(`${x.sub} 세부`, `${x.sub} details`)}</div> : null}
          <KnobRow x={x} {...row} />
        </div>
      ))}
    </div>
  );
}

type DrawerProps = Omit<RowProps, "x"> & { g: string; gi: number; isOpen: boolean; flip: () => void; more: boolean; flipMore: () => void };

/** 서랍 하나: 머리(접으면 앞 손잡이 값 한 줄) + 앞 손잡이 + "세부 N개" */
function Drawer({ g, gi, isOpen, flip, more, flipMore, ...row }: DrawerProps) {
  const { S, D } = row;
  const shown = KNOBS.filter(x => x.g === gi && !hiddenPair(x, S, D));
  const front = shown.filter(x => x.easy),
    detail = shown.filter(x => !x.easy);
  return (
    <div className="dw">
      <div
        className="dwh fold"
        role="button"
        tabIndex={0}
        aria-expanded={isOpen}
        onClick={flip}
        onKeyDown={e => {
          if (e.key === "Enter" || e.key === " ") {
            e.preventDefault();
            flip();
          }
        }}
      >
        <span className="car">{isOpen ? "▾" : "▸"}</span>
        <b>{g}</b>
        <span className="sum">{isOpen ? "" : drawerSum(front.length ? front : detail, S, D)}</span>
      </div>
      {isOpen && (
        <div className="dwb">
          {front.map(x => (
            <KnobRow key={x.k} x={x} {...row} />
          ))}
          {!front.length && !more && <div className="kl">{t("여기는 모두 기본값으로 둬도 돼요", "These can all stay at default")}</div>}
          {detail.length > 0 && (
            <button className="mb" onClick={flipMore}>
              {more ? "▾" : "▸"} {t(`세부 ${detail.length}개`, `${detail.length} details`)}
            </button>
          )}
          {more && <DrawerMore detail={detail} {...row} />}
        </div>
      )}
    </div>
  );
}

type PanelProps = Omit<RowProps, "x"> & {
  make: React.ReactNode;
  top?: React.ReactNode;
  open: Record<string, boolean>;
  setOpen: (o: Record<string, boolean>) => void;
};

export function KnobPanel({ make, top, open, setOpen, ...row }: PanelProps) {
  const [more, setMore] = useState<Record<string, boolean>>({});
  return (
    <>
      {make && (
        <div className="dw pin">
          <div className="dwh">
            <b>{GROUPS[0]}</b>
          </div>
          <div className="dwb">{make}</div>
        </div>
      )}
      {top}
      {GROUPS.map((g, gi) => {
        if (!gi || !KNOBS.some(x => x.g === gi)) return null;
        const isOpen = open[g] ?? true;
        return (
          <Drawer
            key={g}
            g={g}
            gi={gi}
            isOpen={isOpen}
            flip={() => setOpen({ ...open, [g]: !isOpen })}
            more={!!more[g]}
            flipMore={() => setMore({ ...more, [g]: !more[g] })}
            {...row}
          />
        );
      })}
    </>
  );
}

export const knobsFor = (g: Knob["g"]) => KNOBS.filter(x => x.g === g);
