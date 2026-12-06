// ⓘ 설명 카드: 칸 밑 펼침 대신 큰 떠 있는 카드 + 움직이는 그림(조사 docs/reference/research/help_ui.md).
// 누를 때만 뜸 · ⓘ 를 꼬리로 가리킴 · ✕·Esc·바깥 누르기·창 크기 바꾸기 = 닫힘 · 바깥 누르기로 닫히니 한 번에 하나.
import { useEffect, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import { createPortal } from "react-dom";
import { t } from "./i18n";

// 그림 카드 = 크게, 항목 옆. 자리가 모자라면 MIN 까지 줄임
const W_PIC = 760,
  W_PIC_MIN = 460,
  W_TEXT = 300,
  GAP = 12,
  EDGE = 8,
  TAIL = 12;
const NARROW = 760; // 이보다 좁은 화면(휴대폰, styles.css 와 같은 값) = 화면 폭에 맞춰 ⓘ 아래(자리 없으면 위)에

type Pos = { x: number; y: number; w: number; tail: number; side: "l" | "r" };

/** 자리: ⓘ 가 든 칸 왼쪽(오른쪽 칸 제목을 안 가림), 왼쪽에 자리가 없으면 ⓘ 오른쪽. 위아래는 화면 안으로.
 *  카드 폭을 먼저 정해야 높이를 잼(el 폭을 여기서 바꿈) */
function placeCard(btn: HTMLElement, el: HTMLDivElement, pic: boolean): Pos {
  const r = btn.getBoundingClientRect();
  if (innerWidth <= NARROW) {
    const w = innerWidth - 2 * EDGE;
    el.style.width = w + "px";
    const h = el.offsetHeight,
      below = r.bottom + GAP;
    const y = below + h <= innerHeight - EDGE ? below : Math.max(EDGE, Math.min(r.top - GAP - h, innerHeight - h - EDGE));
    return { x: EDGE, y, w, tail: -1, side: "l" };
  }
  const box = (btn.closest(".step, .kn, .card") ?? btn).getBoundingClientRect();
  const roomL = box.left - GAP - EDGE,
    roomR = innerWidth - r.right - GAP - EDGE;
  // 그림 카드: 왼쪽에 다 들어가면 왼쪽, 아니면 넓은 쪽(도구 줄처럼 화면 가운데 있는 단추)
  const toLeft = pic ? roomL >= W_PIC || (roomL >= W_PIC_MIN && roomL >= roomR) : roomL >= W_TEXT;
  const w = pic ? Math.max(W_PIC_MIN, Math.min(W_PIC, toLeft ? roomL : roomR)) : W_TEXT;
  el.style.width = w + "px";
  const h = el.offsetHeight;
  const x = toLeft ? box.left - GAP - w : Math.min(r.right + GAP, innerWidth - w - EDGE);
  const cy = r.top + r.height / 2;
  const y = Math.min(Math.max(cy - 40, EDGE), innerHeight - h - EDGE);
  return { x, y, w, tail: Math.min(Math.max(cy - y - TAIL / 2, TAIL), h - 2 * TAIL), side: toLeft ? "r" : "l" };
}

/** 바깥 누르기·Esc·창 크기 바꾸기 = 닫힘(닫기 손잡이는 렌더마다 새로 옴 → ⓘ 가 바뀔 때만 다시 붙임) */
function useDismiss(btn: HTMLElement, el: React.RefObject<HTMLDivElement | null>, onClose: () => void) {
  const close = useRef(onClose);
  useLayoutEffect(() => {
    close.current = onClose;
  }, [onClose]);
  useEffect(() => {
    const down = (e: PointerEvent) => {
      const t = e.target as Node;
      if (!el.current?.contains(t) && !btn.contains(t)) close.current();
    };
    const key = (e: KeyboardEvent) => {
      if (e.key === "Escape") {
        e.stopPropagation();
        close.current();
      }
    };
    const resize = () => close.current();
    document.addEventListener("pointerdown", down, true);
    window.addEventListener("keydown", key, true);
    window.addEventListener("resize", resize);
    return () => {
      document.removeEventListener("pointerdown", down, true);
      window.removeEventListener("keydown", key, true);
      window.removeEventListener("resize", resize);
    };
  }, [btn, el]);
}

type CardProps = { btn: HTMLElement; pic?: ReactNode; title?: string; children: ReactNode; onClose: () => void };

export function InfoCard({ btn, pic, title, children, onClose }: CardProps) {
  const el = useRef<HTMLDivElement>(null);
  const [pos, setPos] = useState<Pos | null>(null);
  useLayoutEffect(() => setPos(placeCard(btn, el.current!, !!pic)), [btn, pic]);
  useDismiss(btn, el, onClose);

  return createPortal(
    <div
      ref={el}
      className="icard"
      role="dialog"
      aria-label={title ?? t("설명", "Help")}
      style={{ width: pos?.w ?? W_TEXT, left: pos?.x ?? 0, top: pos?.y ?? 0, visibility: pos ? "visible" : "hidden" }}
    >
      {pos && pos.tail >= 0 && <i className={"tail " + pos.side} style={{ top: pos.tail }} />}
      <button className="ix" title={t("닫기 (Esc)", "Close (Esc)")} onClick={onClose}>
        ✕
      </button>
      {title && <h5>{title}</h5>}
      {pic && <div className="ipic">{pic}</div>}
      {children && <div className="itext">{children}</div>}
    </div>,
    document.body,
  );
}
