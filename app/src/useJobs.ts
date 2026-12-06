// 작업 줄: 뒤쪽 작업 목록·컴퓨터 정보를 받아 두고, 지금 원본·설정으로 작업을 넣음
import { useCallback, useEffect, useState } from "react";
import { invoke, listen, type Info, type Job, type Noise, type Settings, type SysInfo } from "./api";
import { defaultDest, nameTail } from "./dest";
import type { Defaults } from "./knobdefs";
import { defOf, fit, jobFields, outLabel, type Out } from "./outdef";
import type { Prefs } from "./prefs";
import { t } from "./i18n";

export type AddJob = (S: Settings, extra?: Partial<Job>, out?: Out) => Promise<number | null>;

/** 뒤쪽에 넘길 작업 한 줄(노이즈 기록 파일은 따로 붙임). o = 저장 형식(없으면 = 구간 시험·속도 재기) */
function buildJob(S: Settings, extra: Partial<Job>, o: Out | null, info: Info, prefs: Prefs, sys: SysInfo | null) {
  const memGb = sys ? +((sys.memory_gb * prefs.memPct) / 100).toFixed(1) : null;
  const job = {
    id: 0,
    name: info.name,
    src: info.path,
    out: "",
    dest: null as string | null,
    settings: S,
    summary: "",
    format: null,
    mem_gb: memGb,
    workers: prefs.workers,
    strip_from: prefs.stripFrom,
    threads: prefs.threads,
    state: "wait",
    progress: {},
    message: "",
    output: null,
    noise: null as string | null,
    start: null,
    count: null,
    kind: null,
    video: null,
    video_bits: null,
    trails: prefs.trails === null ? null : String(prefs.trails),
    trails_gap: info.kind !== "video" ? prefs.trailsGap : null,
    photo_color: null,
    photo_tone: null,
    photo_bits: null,
    video_color: null,
    video_tone: null,
    video_profile: null,
    video_crf: null,
    video_only: false,
    ...(o ? jobFields(o, info) : {}),
    ...extra,
  };
  if (o) job.summary += ` · ${outLabel(o, info)}`;
  return job;
}

export function useJobs(info: Info | null, prefs: Prefs, noise: Noise, D: Defaults, toast: (m: string) => void) {
  const [sys, setSys] = useState<SysInfo | null>(null);
  const [jobs, setJobs] = useState<Job[]>([]);
  useEffect(() => {
    invoke<SysInfo>("system_info")
      .then(setSys)
      .catch(e => toast(String(e)));
    invoke<Job[]>("job_list")
      .then(setJobs)
      .catch(e => toast(String(e)));
    const un = listen<Job[]>("jobs", setJobs);
    return () => void un.then(f => f());
  }, [toast]);

  const addJob: AddJob = useCallback(
    async (S, extra = {}, out) => {
      if (!info) return null;
      const o = out ?? (extra.kind ? null : fit(defOf(prefs.outDef, info), info).o);
      const job = buildJob(S, extra, o, info, prefs, sys);
      if (noise.mode === "manual") {
        try {
          job.noise = await invoke<string>("noise_write", { data: noise.data, meta: { source: info.path, from: noise.from }, path: null });
          job.summary += t(" · 노이즈 손으로 잰 값", " · hand-measured noise");
        } catch (e) {
          toast(String(e));
          return null;
        }
      }
      if (!job.kind && !job.dest)
        job.dest = defaultDest(info, job.video ?? null, prefs.outDir[info.path] ?? prefs.outDef.dest ?? undefined, {
          frames: info.kind === "video" && !!job.format,
          videoOnly: job.video_only,
          tail: o ? nameTail(S, D, o, info) : "",
        });
      if (job.trails && job.kind !== "speed")
        job.summary +=
          job.trails === "all"
            ? t(" · 별 궤적(전부)", " · star trails (all)")
            : t(` · 별 궤적(최근 ${job.trails}장)`, ` · star trails (last ${job.trails} frames)`);
      if (job.kind === "speed") job.trails = null; // 속도 재기는 궤적 없이
      try {
        const id = await invoke<number>("job_add", { job });
        if (!extra.kind) toast(t("작업 줄에 넣었어요. 저장·작업 탭에서 볼 수 있어요", "Added to the queue. You can see it in the Save · Jobs tab."));
        return id;
      } catch (e) {
        toast(String(e));
        return null;
      }
    },
    [info, prefs, sys, toast, noise, D],
  );
  return { sys, jobs, addJob };
}
