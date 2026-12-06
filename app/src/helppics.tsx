// ⓘ 카드 속 설명 그림(크게, 항목을 눌러 그 항목만 봄).
// 그림 아래 글이 단계마다 바뀜, 한 번 돌고 멈춤 + 다시 보기. 그림 대본은 helpstories.ts.
import { useEffect, useRef, useState } from "react";
import { alignCh, flickerCh, noiseCh, skyCh, type Chapter } from "./helpstories";
import { t } from "./i18n";

const NS = "http://www.w3.org/2000/svg";
export const CANCEL = Symbol("cancel");
const ease = (t: number) => (t < 0.5 ? 2 * t * t : 1 - (-2 * t + 2) ** 2 / 2);
type At = Record<string, string | number>;

/** 그림 무대: 그리기·글 바꾸기·움직이기. 카드가 닫히면 다음 움직임에서 CANCEL 로 멈춤 */
// 도움말 그림 색(helpstories 는 빨강·파랑 값이 달라 따로 둠)
export const HC = { RED: "#ff5a4f", OK: "#34c18a", AC: "#6ea3ff", WARN: "#f3c64f", SUB: "#8b98b9" };
export const fadeIn = (s: Stage, e: Element, ms: number) => s.tween(ms, t => e.setAttribute("opacity", String(t)));

export class Stage {
  readonly reduce = matchMedia("(prefers-reduced-motion: reduce)").matches;
  constructor(
    readonly svg: SVGSVGElement,
    private sayEl: HTMLElement,
    private alive: () => boolean,
  ) {}
  el(tag: string, at: At = {}, parent: Element = this.svg) {
    const e = document.createElementNS(NS, tag);
    for (const k in at) e.setAttribute(k, String(at[k]));
    parent.appendChild(e);
    return e;
  }
  txt(s: string, at: At, parent: Element = this.svg) {
    const e = this.el("text", { fill: "#e2e8f5", "font-size": 15, "font-weight": 700, ...at }, parent);
    e.textContent = s;
    return e;
  }
  say(html: string) {
    this.sayEl.innerHTML = html;
  }
  tween(ms: number, fn: (t: number) => void) {
    return new Promise<void>((res, rej) => {
      if (this.reduce) {
        fn(1);
        return res();
      }
      const t0 = performance.now();
      const step = () => {
        if (!this.alive()) return rej(CANCEL);
        const t = Math.min(1, (performance.now() - t0) / ms);
        fn(ease(t));
        if (t < 1) requestAnimationFrame(step);
        else res();
      };
      requestAnimationFrame(step);
    });
  }
  wait(ms: number) {
    return new Promise<void>((res, rej) => setTimeout(() => (this.alive() ? res() : rej(CANCEL)), this.reduce ? 0 : ms));
  }
}

/** 항목 단추 + 그림 + 글. 단추를 누르면 그 항목만 처음부터 */
function HelpStory({ chapters, h }: { chapters: Chapter[]; h: number }) {
  const svg = useRef<SVGSVGElement>(null),
    say = useRef<HTMLDivElement>(null);
  const [cur, setCur] = useState(0);
  const [run, setRun] = useState(0);
  useEffect(() => {
    let alive = true;
    svg.current!.innerHTML = "";
    chapters[cur][1](new Stage(svg.current!, say.current!, () => alive)).catch(e => {
      if (e !== CANCEL) throw e;
    });
    return () => {
      alive = false;
    };
  }, [cur, run, chapters]);
  const play = (i: number) => {
    setCur(i);
    setRun(n => n + 1);
  };
  return (
    <div className="story">
      <div className="stabs">
        {chapters.map(([name], i) => (
          <button key={name} className={i === cur ? "on" : ""} onClick={() => play(i)}>
            {name}
          </button>
        ))}
      </div>
      <svg ref={svg} viewBox={`0 0 720 ${h}`} aria-hidden="true" />
      <div className="say" ref={say} />
      <button className="replay" onClick={() => play(cur)}>
        {t("↻ 다시 보기", "↻ Replay")}
      </button>
    </div>
  );
}

/** 진짜 사진 나란히(그림으로 바로 보이는 항목) */
export const Shots = ({
  items,
  note,
  cols = items.length,
  ratio = items.length === 2 ? "230 / 190" : "1",
}: {
  items: [string, string][];
  note?: string;
  cols?: number;
  ratio?: string;
}) => (
  <div className="shots">
    <div className="sgrid" style={{ gridTemplateColumns: `repeat(${cols}, 1fr)` }}>
      {items.map(([name, file]) => (
        <figure key={file}>
          {/* 비율을 미리 정해야 카드 높이를 사진이 뜨기 전에 잼 */}
          <img src={`/help/${file}.jpg`} alt={name} style={{ aspectRatio: ratio }} />
          <figcaption>{name}</figcaption>
        </figure>
      ))}
    </div>
    {note && <div className="say">{note}</div>}
  </div>
);
export const Story = HelpStory;

export const AlignPic = () => <HelpStory chapters={alignCh} h={400} />;
export const SkyPic = () => <HelpStory chapters={skyCh} h={360} />;
export const NoisePic = () => <HelpStory chapters={noiseCh} h={360} />;
export const FlickerPic = () => <HelpStory chapters={flickerCh} h={340} />;
