// 여러 탭이 같이 쓰는 작은 계산
import { useEffect, useRef } from "react";
import type { FullScan } from "./useSource";
import { t } from "./i18n";

/** 걸리는 시간 글자. minSec = 1분 안쪽일 때 가장 작은 초(작업 줄은 "0초" 대신 1초) */
export function dur(sec: number, minSec = 0) {
  const m = Math.round(sec / 60);
  const h = Math.floor(m / 60),
    s = Math.max(minSec, Math.round(sec));
  return m >= 60 ? t(`${h}시간 ${m % 60}분`, `${h} h ${m % 60} min`) : m >= 1 ? t(`${m}분`, `${m} min`) : t(`${s}초`, `${s} s`);
}

/** 깜빡임 재기 남은 분(마지막 소식 때 빠르기로), 아직 한 장도 안 끝났으면 null */
export const minutesLeft = (f: FullScan) => (f.done > 0 ? (((f.at - f.t0) / f.done) * (f.total - f.done)) / 60000 : null);

/** 속도 재기 = 가운데 이만큼 장 */
export const SPEED_N = 12;
export function middle(frames: number) {
  const count = Math.min(SPEED_N, frames);
  return { start: Math.max(0, Math.floor((frames - count) / 2)), count };
}

/** 열린 메뉴: Esc·메뉴 바깥 누르기로 닫음. 돌려주는 ref 를 메뉴(단추 포함) 감싼 칸에 */
export function useDismiss(open: boolean, close: () => void) {
  const box = useRef<HTMLDivElement>(null);
  useEffect(() => {
    if (!open) return;
    const down = (e: PointerEvent) => {
      if (!box.current?.contains(e.target as Node)) close();
    };
    const key = (e: KeyboardEvent) => {
      if (e.key !== "Escape") return;
      e.stopPropagation();
      close();
    };
    document.addEventListener("pointerdown", down, true);
    window.addEventListener("keydown", key, true);
    return () => {
      document.removeEventListener("pointerdown", down, true);
      window.removeEventListener("keydown", key, true);
    };
  }, [open, close]);
  return box;
}
