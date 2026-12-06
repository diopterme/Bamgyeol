// 열린 원본 하나의 상태: 열기·닫기·이어 쓰기, 뒤쪽 훑기 소식, 깜빡임 다시 재기, 장면 줄 그림.
// 보던 자리(탭·장·확대·원래 크기·손으로 잰 노이즈)는 이 브라우저 탭에 적어 두고 새로고침 뒤 이어 씀.
import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import {
  invoke,
  listen,
  openPic,
  thumbs,
  type FlickerData,
  type FullScanEv,
  type Info,
  type Noise,
  type Pic,
  type ScanEv,
  type Settings,
  type SkyHist,
  type Thumbs,
} from "./api";
import { KNOBS } from "./knobdefs";
import type { View } from "./previewTiles";
import { loadPlace, savePlace } from "./prefs";
import { t } from "./i18n";

export type Tab = "open" | "prep" | "adj" | "save" | "set";
// at = 단계마다 시작한 때(ms), done·total = 근처 읽기 장 수
export type ScanState = { gen: number; step: Exclude<ScanEv["step"], "pic"> | "probe"; done: number; total: number; text: string; at: Record<string, number> };
export type FullScan = { done: number; total: number; t0: number; at: number }; // 밝기 먼저 훑기 진행(at = 마지막 소식 때)
type Resumed = { info: Info & { gen: number }; flicker: FlickerData; sky: SkyHist; scanning: boolean };

// 미리보기 깜빡임에 쓰는 손잡이(완성본에만 쓰는 '한 번 더'는 빼고) — 바뀌면 다시 잼
const FLICKER_KEYS = KNOBS.filter(x => x.g === 2 && !x.final).map(x => x.k);

/** 보던 자리(원본이 열려 있으면 useSource 가 이 브라우저 탭에 적음) */
export function usePlace() {
  const [tab, setTab] = useState<Tab>("open");
  const [t, setT] = useState(0);
  const [view, setView] = useState<View>({ z: 1, cx: 0, cy: 0 });
  const [fullRes, setFullRes] = useState(false);
  const [noise, setNoise] = useState<Noise>({ mode: "auto" });
  return useMemo(() => ({ tab, setTab, t, setT, view, setView, fullRes, setFullRes, noise, setNoise }), [tab, t, view, fullRes, noise]);
}
type Place = ReturnType<typeof usePlace>;

/** 장면 줄 그림: 훑기가 끝나거나 전체 훑기·훑기 전 그림이 새로 오면 다시 받음 */
function useThumbs(scanGen: number, isFull: boolean, stripRev: number, toast: (m: string) => void) {
  const [th, setTh] = useState<Thumbs | null>(null);
  useEffect(() => {
    setTh(null);
    if (scanGen >= 0)
      thumbs()
        .then(x => setTh({ ...x, ks: x.ks }))
        .catch(e => toast(String(e)));
  }, [scanGen, isFull, stripRev, toast]);
  return th;
}

/** 깜빡임 손잡이가 바뀌면 다시 재서 그래프·칸 자료를 바꿈(미리보기도 같은 값을 씀). 다른 손잡이로는 안 잼 */
function useFlickerRemeasure(A: Settings, scanGen: number, isFull: boolean, setFlk: (f: FlickerData) => void, toast: (m: string) => void) {
  const aNow = useRef(A);
  useEffect(() => {
    aNow.current = A;
  }, [A]);
  const flKey = FLICKER_KEYS.map(k => JSON.stringify(A[k])).join();
  useEffect(() => {
    if (scanGen < 0) return;
    const settings = aNow.current;
    const id = window.setTimeout(() => {
      invoke<FlickerData>("flicker_for", { settings })
        .then(setFlk)
        .catch(e => toast(String(e)));
    }, 250);
    return () => clearTimeout(id);
  }, [flKey, scanGen, isFull, setFlk, toast]);
}

type Num = { current: number };
type Refs = { genRef: Num; openingRef: Num; hasInfoRef: { current: boolean } };

/** 열린 원본 상태 한 벌(setter 는 그대로 안정) */
function useSourceState() {
  const [info, setInfo] = useState<Info | null>(null);
  const [scan, setScan] = useState<ScanState | null>(null);
  const [pic, setPic] = useState<Pic | null>(null);
  const [flk, setFlk] = useState<FlickerData | null>(null);
  const [full, setFull] = useState<FullScan | null>(null);
  const [stripRev, setStripRev] = useState(0); // 훑기 전 장면 줄 그림이 생기면 늘어남
  const [skyRev, setSkyRev] = useState(0);
  const [skyEdited, setSkyEdited] = useState(false);
  const skyChanged = useCallback((edited: boolean) => {
    setSkyEdited(edited);
    setSkyRev(r => r + 1);
  }, []);
  return { info, setInfo, scan, setScan, pic, setPic, flk, setFlk, full, setFull, stripRev, setStripRev, skyRev, skyEdited, setSkyEdited, skyChanged };
}
type St = ReturnType<typeof useSourceState>;

/** 원본이 열려 있으면 보던 자리를 이 브라우저 탭에 적음 */
function useSavePlace(info: Info | null, place: Place) {
  const { tab, t, view, fullRes, noise } = place;
  useEffect(() => {
    if (info) savePlace({ path: info.path, tab, t, view, fullRes, noise });
  }, [info, tab, t, view, fullRes, noise]);
}

/** 새로고침·다시 접속: 뒤쪽에 열려 있는 원본을 다시 열지 않고 이어 씀(하늘 붓칠·훑은 값 그대로) */
function useResume(st: St, place: Place, refs: Refs) {
  const { setInfo, setFlk, setSkyEdited, setScan, setFull, setPic } = st;
  const { setTab, setT, setView, setFullRes, setNoise } = place;
  const { genRef, openingRef } = refs;
  return useCallback(async () => {
    const my = openingRef.current;
    const r = await invoke<Resumed | null>("resume").catch(() => null);
    if (!r || my !== openingRef.current || r.info.gen < genRef.current) return; // 열린 것 없음·그새 다른 것 엶
    const i = r.info,
      p = loadPlace(),
      at = p?.path === i.path ? p : null;
    genRef.current = i.gen;
    setInfo(i);
    setFlk(r.flicker);
    setSkyEdited(r.sky.edited);
    setScan({ gen: i.gen, step: "ready", done: 0, total: 0, text: "", at: {} });
    setFull(r.scanning ? { done: 0, total: i.frames, t0: Date.now(), at: Date.now() } : null);
    setT(Math.min(at?.t ?? Math.floor(i.frames / 2), i.frames - 1));
    setView(at?.view ?? { z: 1, cx: i.width / 2, cy: i.height / 2 });
    setFullRes(at?.fullRes ?? false);
    if (at?.noise) setNoise(at.noise as Noise);
    setTab((at?.tab as Tab) ?? "prep");
    openPic(i.gen)
      .then(setPic)
      .catch(() => {}); // 가운데 장 그림은 열기 탭 꾸밈 — 없으면 "꺼내는 중" 자리만 남음
  }, [setInfo, setFlk, setSkyEdited, setScan, setFull, setPic, setT, setView, setFullRes, setNoise, setTab, genRef, openingRef]);
}

/** 훑기 소식 하나로 다음 진행 상태(단계마다 처음 온 때를 적어 둠) */
function nextScan(s: ScanState | null, ev: ScanEv, step: ScanState["step"]): ScanState {
  const at = s?.gen === ev.gen ? s.at : {};
  const luma = step === "luma";
  return {
    gen: ev.gen,
    step,
    done: luma ? (ev.done ?? 0) : (s?.done ?? 0),
    total: luma ? (ev.total ?? 0) : (s?.total ?? 0),
    text: ev.text ?? "",
    at: step in at ? at : { ...at, [step]: Date.now() },
  };
}

/** 뒤쪽 소식: 훑기 단계 · 훑기 전 장면 줄 · 밝기 먼저 훑기 */
function useBackendEvents(st: St, refs: Refs, resume: () => void, toast: (m: string) => void) {
  const { setScan, setPic, setFlk, setStripRev, setFull } = st;
  const { genRef, hasInfoRef } = refs;
  useEffect(() => {
    const un = [
      listen<ScanEv>("scan", ev => {
        if (ev.gen < genRef.current) return;
        genRef.current = ev.gen;
        if (ev.step === "pic")
          return void openPic(ev.gen)
            .then(p => ev.gen === genRef.current && setPic(p))
            .catch(() => {}); // 꾸밈 그림(useResume 과 같음)
        const step = ev.step;
        setScan(s => nextScan(s, ev, step));
        if (step === "ready" && !hasInfoRef.current) resume(); // 여는 도중에 새로고침함 → 다 열리면 이어 씀
        if (step === "ready" && ev.flicker) setFlk(ev.flicker); // 미리보기로는 열기 탭이 3초 센 뒤
      }),
      listen<{ gen: number }>("strip", ev => {
        if (ev.gen === genRef.current) setStripRev(r => r + 1);
      }),
      listen<FullScanEv>("fullscan", ev => {
        if (ev.gen !== genRef.current) return;
        if (ev.step === "luma") return setFull(f => f && { ...f, done: ev.done ?? f.done, total: ev.total ?? f.total, at: Date.now() });
        setFull(null);
        if (ev.step === "done" && ev.flicker) setFlk(ev.flicker);
        else toast(t(`밝기 훑기 실패: ${ev.text ?? ""}`, `Brightness scan failed: ${ev.text ?? ""}`));
      }),
    ];
    return () => un.forEach(p => p.then(f => f()));
  }, [toast, resume, setScan, setPic, setFlk, setStripRev, setFull, genRef, hasInfoRef]);
}

/** 밝기 먼저 훑기 시작·그만두기 */
function useFullScanControl(info: Info | null, A: Settings, setFull: St["setFull"], toast: (m: string) => void) {
  const scanAll = useCallback(() => {
    if (!info) return;
    const now = Date.now();
    setFull({ done: 0, total: info.frames, t0: now, at: now });
    invoke("scan_all", { settings: A }).catch(e => {
      setFull(null);
      toast(String(e));
    });
  }, [info, A, toast, setFull]);
  const stopScan = useCallback(() => {
    setFull(null);
    invoke("scan_stop").catch(e => toast(String(e)));
  }, [toast, setFull]);
  return { scanAll, stopScan };
}

/** 원본 열기(앞 응답은 차례 번호로 버림) */
function useOpenPath(A: Settings, st: St, refs: Refs, place: Place, onOpened: (path: string, i: Info) => void) {
  const { setInfo, setScan, setPic, setFlk, setFull, setSkyEdited } = st;
  const { setT, setView, setFullRes, setNoise } = place;
  const { genRef, openingRef } = refs;
  return useCallback(
    async (path: string) => {
      setFlk(null);
      setFull(null);
      setNoise({ mode: "auto" }); // 새 원본 = 새 미리보기 세션(자동으로 잼)
      setFullRes(false);
      setSkyEdited(false);
      setInfo(null);
      setPic(null);
      const my = ++openingRef.current;
      genRef.current++; // 뒤쪽도 열 때마다 1 늘림 → 앞 원본 소식은 버림
      setScan({ gen: genRef.current, step: "probe", done: 0, total: 0, text: "", at: { probe: Date.now() } });
      try {
        const i = await invoke<Info & { gen: number }>("open_source", { path, settings: A });
        if (my !== openingRef.current) return; // 살펴보는 동안 그만둠·다른 것 엶
        genRef.current = Math.max(genRef.current, i.gen);
        setInfo(i);
        setT(Math.floor(i.frames / 2));
        setView({ z: 1, cx: i.width / 2, cy: i.height / 2 });
        onOpened(path, i);
      } catch (e) {
        if (my !== openingRef.current) return;
        setInfo(null);
        setScan({ gen: genRef.current, step: "error", done: 0, total: 0, text: String(e), at: {} });
      }
    },
    [A, onOpened, setNoise, setFullRes, setT, setView, setFlk, setFull, setSkyEdited, setInfo, setPic, setScan, genRef, openingRef],
  );
}

/** 여는 중 그만두기·연 것 닫기 → 처음 화면 */
function useCloseSource(st: St, refs: Refs, setTab: Place["setTab"], toast: (m: string) => void) {
  const { setInfo, setScan, setPic, setFlk, setFull } = st;
  const { genRef, openingRef } = refs;
  return useCallback(() => {
    openingRef.current++;
    genRef.current++; // 뒤에서 오던 앞 원본 소식은 버림
    invoke<number>("close_source")
      .then(g => {
        genRef.current = Math.max(genRef.current, g);
      })
      .catch(e => toast(String(e)));
    savePlace(null);
    setInfo(null);
    setScan(null);
    setPic(null);
    setFlk(null);
    setFull(null);
    setTab("open");
  }, [toast, setTab, setInfo, setScan, setPic, setFlk, setFull, genRef, openingRef]);
}

export function useSource(A: Settings, toast: (m: string) => void, place: Place, onOpened: (path: string, i: Info) => void) {
  const st = useSourceState();
  const genRef = useRef(0);
  const openingRef = useRef(0); // openPath 차례: 그만두기·새로 열기면 늘어 앞 응답을 버림
  const hasInfoRef = useRef(false);
  const refs: Refs = { genRef, openingRef, hasInfoRef };
  const { info, scan, pic, flk, full, skyRev, skyEdited, skyChanged } = st;
  useEffect(() => {
    hasInfoRef.current = !!info;
  }, [info]);
  useSavePlace(info, place);
  const resume = useResume(st, place, refs);
  useEffect(() => {
    resume();
  }, [resume]);
  useBackendEvents(st, refs, resume, toast);

  const scanGen = scan?.step === "ready" ? scan.gen : -1;
  const isFull = !!flk?.full;
  const th = useThumbs(scanGen, isFull, st.stripRev, toast);
  useFlickerRemeasure(A, scanGen, isFull, st.setFlk, toast);
  const { scanAll, stopScan } = useFullScanControl(info, A, st.setFull, toast);
  const openPath = useOpenPath(A, st, refs, place, onOpened);
  const closeSource = useCloseSource(st, refs, place.setTab, toast);

  const ready = !!flk && !!info && scan?.step === "ready";
  return useMemo(
    () => ({ info, scan, pic, flk, full, th, ready, skyRev, skyEdited, skyChanged, openPath, closeSource, scanAll, stopScan }),
    [info, scan, pic, flk, full, th, ready, skyRev, skyEdited, skyChanged, openPath, closeSource, scanAll, stopScan],
  );
}
