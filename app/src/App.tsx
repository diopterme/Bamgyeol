// 앱 틀: 탭 5개. 상태는 여기 하나에 모아(Ctx) 탭에 내려 줌 — 원본은 useSource, 작업 줄은 useJobs
import { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from "react";
import {
  IN_TAURI,
  REMOTE,
  invoke,
  type FlickerData,
  type Info,
  type Job,
  type Noise,
  type Pic,
  type SchemaKey,
  type Settings,
  type SysInfo,
  type Thumbs,
} from "./api";
import { Icon, type IconName } from "./icons";
import { defaultsOf, setKey, type Defaults } from "./knobdefs";
import type { Out } from "./outdef";
import type { View } from "./previewTiles";
import { loadPrefs, savePrefs, type Prefs } from "./prefs";
import { useJobs, type AddJob } from "./useJobs";
import { usePlace, useSource, type FullScan, type ScanState, type Tab } from "./useSource";
import { OpenTab } from "./tabs/OpenTab";
import { PrepTab } from "./tabs/PrepTab";
import { AdjustTab } from "./tabs/AdjustTab";
import { SaveTab } from "./tabs/SaveTab";
import { SetTab } from "./tabs/SetTab";
import { ServerPicker } from "./ServerPicker";
import { KO, t } from "./i18n";

const TABS: [Tab, string, IconName][] = [
  ["open", t("열기", "Open"), "open"],
  ["prep", t("정렬", "Align"), "prep"],
  ["adj", t("섞기·미리보기", "Blend · Preview"), "adj"],
  ["save", t("저장·작업", "Save · Jobs"), "save"],
  ["set", t("환경설정", "Settings"), "set"],
];
const TOAST_MS = 2600;
// index.html 은 lang="ko" 고정 → 고른 언어로
document.documentElement.lang = KO ? "ko" : "en";
if (!KO) document.title = "Bamgyeol: night sky noise removal";

// 앱 자동 시험(auto.ts)이 이 모양 그대로 씀 — 필드 이름을 바꾸면 auto.ts 도 같이
export type Ctx = {
  tab: Tab;
  setTab: (t: Tab) => void;
  D: Defaults;
  schema: SchemaKey[];
  info: Info | null;
  scan: ScanState | null;
  flk: FlickerData | null;
  ready: boolean;
  full: FullScan | null;
  scanAll: () => void; // 밝기 먼저 훑기(열 때는 안 훑고 고를 때만)
  stopScan: () => void;
  openPath: (p: string) => void;
  closeSource: () => void; // 여는 중 그만두기·연 것 닫기 → 처음 화면
  pic: Pic | null; // 열기 화면 큰 그림(가운데 장)
  A: Settings;
  setA: (k: string, v: unknown) => void;
  replaceA: (s: Settings) => void;
  t: number;
  setT: (t: number) => void;
  view: View;
  setView: (v: View) => void;
  split: number;
  setSplit: (p: number) => void;
  lumaAuto: number;
  sys: SysInfo | null;
  jobs: Job[];
  prefs: Prefs;
  setPrefs: (p: Partial<Prefs>) => void;
  toast: (m: string) => void;
  addJob: (S: Settings, extra?: Partial<Job>, out?: Out) => Promise<number | null>; // out = 저장 형식(없으면 환경설정 기본값, 시험·속도 재기는 안 씀)
  th: Thumbs | null;
  noise: Noise;
  setNoise: (n: Noise) => void;
  fullRes: boolean; // 큰 원본 미리보기를 원래 크기로(기본 = 4K 이하로 줄여 빠르게)
  setFullRes: (on: boolean) => void;
  skyRev: number; // 준비 탭에서 하늘 본을 고침 → 겹쳐 보기·결과 다시 받음
  skyEdited: boolean;
  skyChanged: (edited: boolean) => void;
};

function useToast() {
  const [msg, setMsg] = useState("");
  const timer = useRef(0);
  const toast = useCallback((m: string) => {
    setMsg(m);
    clearTimeout(timer.current);
    timer.current = window.setTimeout(() => setMsg(""), TOAST_MS);
  }, []);
  return { msg, toast };
}

function usePrefs() {
  const [prefs, setPrefsState] = useState<Prefs>(loadPrefs);
  const setPrefs = useCallback((p: Partial<Prefs>) => setPrefsState(o => ({ ...o, ...p })), []);
  useEffect(() => savePrefs(prefs), [prefs]);
  useEffect(() => {
    document.documentElement.dataset.theme = prefs.theme;
  }, [prefs.theme]);
  return [prefs, setPrefs] as const;
}

/** 브라우저 흉내 시험용: ?demo=adj 면 예시를 열고 그 탭으로(?photo = 사진 묶음, ?job = 작업 하나 넣기) */
function useDemo(ready: boolean, openPath: (p: string) => void, setTab: (t: Tab) => void, addJob: AddJob) {
  const done = useRef(false);
  const addJobNow = useRef(addJob);
  useLayoutEffect(() => {
    addJobNow.current = addJob;
  }, [addJob]);
  useEffect(() => {
    const q = new URLSearchParams(location.search);
    if (IN_TAURI || !q.has("demo") || !ready || done.current) return;
    done.current = true;
    openPath(q.get("photo") ? "/예시/사진 묶음" : "/예시/청량산 고정 타임랩스.mov");
    const tb = q.get("demo") as Tab;
    if (tb) setTimeout(() => setTab(tb), 1500);
    if (q.has("job")) setTimeout(() => addJobNow.current({}, { summary: "섬세하게 5장" }), 1700);
  }, [ready, openPath, setTab]);
}

/** 앱 자동 시험: 뒤쪽이 시험할 원본을 주면 auto.ts 를 불러 돌림 */
function useAutoTest(ready: boolean, ctx: Ctx, toast: (m: string) => void) {
  const ctxRef = useRef(ctx); // 시험은 늘 지금 Ctx 를 읽음(100ms 마다 get())
  useLayoutEffect(() => {
    ctxRef.current = ctx;
  }, [ctx]);
  useEffect(() => {
    if (!(IN_TAURI || REMOTE) || !ready) return;
    invoke<{ src: string; out: string | null } | null>("auto_target")
      .then(a => {
        if (a) import("./auto").then(m => m.runAuto(() => ctxRef.current, a.src, a.out));
      })
      .catch(e => toast(String(e)));
  }, [ready, ctxRef, toast]);
}

/** 연 원본을 최근 연 것 맨 앞에(8개까지) */
function useRecent(recent: Prefs["recent"], setPrefs: (p: Partial<Prefs>) => void) {
  return useCallback(
    (path: string, i: Info) =>
      setPrefs({ recent: [{ path, name: i.name, kind: i.kind, when: Date.now() }, ...recent.filter(r => r.path !== path)].slice(0, 8) }),
    [recent, setPrefs],
  );
}

/** 맨 위 탭 줄(정렬·섞기는 원본을 열고 훑기가 끝나야) */
function TabBar({ tab, setTab, ready }: { tab: Tab; setTab: (t: Tab) => void; ready: boolean }) {
  return (
    <div className="tabs">
      {TABS.map(([id, name, ic], i) => (
        <button
          key={id}
          className={"tab" + (tab === id ? " on" : "")}
          onClick={() => setTab(id)}
          disabled={(id === "prep" || id === "adj") && !ready}
          title={(id === "prep" || id === "adj") && !ready ? t("원본을 열고 훑기가 끝나면 열려요", "Opens after you open a source and the scan finishes") : ""}
        >
          <Icon name={ic} />
          <span>{id === "set" ? name : `${i + 1} ${name}`}</span>
        </button>
      ))}
    </div>
  );
}

export default function App() {
  const [prefs, setPrefs] = usePrefs();
  const { msg, toast } = useToast();
  const [schema, setSchema] = useState<SchemaKey[]>([]);
  const D = useMemo(() => defaultsOf(schema), [schema]);
  const [A, setAState] = useState<Settings>(prefs.last ?? {});
  const [split, setSplit] = useState(50);
  const onOpened = useRecent(prefs.recent, setPrefs);
  const place = usePlace();
  const src = useSource(A, toast, place, onOpened);
  const { sys, jobs, addJob } = useJobs(src.info, prefs, place.noise, D, toast);

  useEffect(() => {
    invoke<{ keys: SchemaKey[] }>("schema")
      .then(s => setSchema(s.keys))
      .catch(e => toast(String(e)));
  }, [toast]);
  const setA = useCallback((k: string, v: unknown) => setAState(S => setKey(S, D, k, v)), [D]);
  useEffect(() => setPrefs({ last: A }), [A, setPrefs]);

  const schemaReady = schema.length > 0;
  useDemo(schemaReady, src.openPath, place.setTab, addJob);
  const lumaAuto = src.info?.kind === "raw" ? 0.5 : 1.0;
  const ctx: Ctx = useMemo(
    () => ({ ...place, ...src, D, schema, A, setA, replaceA: setAState, split, setSplit, lumaAuto, sys, jobs, prefs, setPrefs, toast, addJob }),
    [place, src, D, schema, A, setA, split, lumaAuto, sys, jobs, prefs, setPrefs, toast, addJob],
  );
  useAutoTest(schemaReady, ctx, toast);

  const ready = src.ready;
  return (
    <div className="app">
      <TabBar tab={place.tab} setTab={place.setTab} ready={ready} />
      <div className="body">
        <OpenTab c={ctx} />
        {ready && <PrepTab c={ctx} />}
        {ready && <AdjustTab c={ctx} />}
        <SaveTab c={ctx} />
        <SetTab c={ctx} />
      </div>
      {msg && (
        <div className="toast" role="status">
          {msg}
        </div>
      )}
      <ServerPicker />
    </div>
  );
}
