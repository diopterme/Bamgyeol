// 이 컴퓨터에만 두는 화면 설정(서랍 펼침, 최근 연 것, 내 설정, 메모리·동시 처리 손잡이).
import type { Settings } from "./api";
import { OUT_DEF, type OutDefs } from "./outdef";

export type Prefs = {
  drawers: Record<string, boolean>; // 조정 칸 서랍 펼침(없으면 펼침)
  recent: { path: string; name: string; kind: string; when: number }[];
  presets: { name: string; settings: Settings }[];
  last?: Settings; // 지난 설정(다음에 열 때 그대로)
  memPct: number; // 메모리 한도(전체의 %)
  workers: number | null; // 동시 조각 수(null = 자동)
  stripFrom: number | null; // 띠로 나눠 처리할 크기(백만 화소, null = 자동 8K)
  threads: number | null; // 동시 처리 수(null = 자동)
  outDir: Record<string, string>; // 원본마다 저장할 곳(환경설정 기본 자리보다 먼저)
  outDef: OutDefs; // 저장 형식·자리 기본값(환경설정)
  trails: null | "all" | number; // 결과 종류 = 별 궤적(전부 / 최근 N장), null = 노이즈 지우기
  trailN: number; // 최근 N장 손잡이 값(끄고 켜도 기억)
  trailsGap: boolean; // 사진 묶음 별 궤적: 사진 사이 끊긴 점선 이어 주기
  theme: "old" | "new"; // 색 테마: 기존 남색·파랑 / 새 회색·보라(기본 = 기존)
};

// 별 궤적 일단 끔(앱 목적 = 노이즈 제거, 기능은 안 지움). 엔진 --trails·자동 시험은 그대로, 다시 켜려면 true
export const TRAILS_ON = false;

const KEY = "vn-app-prefs-v1";
const DEF: Prefs = {
  drawers: {},
  recent: [],
  presets: [],
  memPct: 75,
  workers: null,
  stripFrom: null,
  threads: null,
  outDir: {},
  outDef: OUT_DEF,
  trails: null,
  trailN: 50,
  trailsGap: true,
  theme: "old",
};

export function loadPrefs(): Prefs {
  try {
    const { photoVideo, ...p } = JSON.parse(localStorage.getItem(KEY) ?? "{}");
    // 예전 "사진 묶음일 때 영상도 저장"(켬) → 사진 묶음 기본값 = 사진 + 영상
    const outDef = p.outDef ?? (photoVideo ? { ...OUT_DEF, photo: { ...OUT_DEF.photo, out: "both" } } : OUT_DEF);
    // 예전에 궤적을 골라 저장한 값이 있어도, 끌 단추가 없으니 시작할 때 끔
    return { ...DEF, ...p, outDef, ...(TRAILS_ON ? {} : { trails: null }) };
  } catch {
    return DEF;
  }
}

export function savePrefs(p: Prefs) {
  try {
    localStorage.setItem(KEY, JSON.stringify(p));
  } catch {
    // 저장 못 해도 앱은 돎(다음에 기본값으로 시작)
  }
}

// 새로고침해도 하던 자리로: 이 브라우저 탭이 보던 원본·탭·장·확대 자리(탭을 닫으면 사라짐)
export type Place = { path: string; tab: string; t: number; view: { z: number; cx: number; cy: number }; fullRes: boolean; noise: unknown };
const PLACE = "vn-app-place-v1";

export function loadPlace(): Place | null {
  try {
    return JSON.parse(sessionStorage.getItem(PLACE) ?? "null");
  } catch {
    return null;
  }
}

export function savePlace(p: Place | null) {
  try {
    if (p) sessionStorage.setItem(PLACE, JSON.stringify(p));
    else sessionStorage.removeItem(PLACE);
  } catch {
    // 저장 못 해도 앱은 돎(새로고침하면 가운데 장부터)
  }
}
