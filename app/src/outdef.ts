// 저장 형식 기본값: 환경설정에 영상·사진 묶음 따로 정해 두면
// 원본을 열 때 저장 탭이 그 값으로 시작하고, 저장 탭에서 바꾸면 그 작업만. 못 담는 조합은 담을 수 있는 형식으로 바꾸고 알림.
import type { Info, Job } from "./api";
import { t } from "./i18n.ts";

export type VFmt = "prores" | "hevc" | "h264";
/** out: 영상 원본 = video·frames(낱장 사진), 사진 묶음 = photos·both(사진 + 영상)·video(영상만).
 *  pfmt null = 원본과 같게(사진 묶음만), pcol·ptone·pbits null = 원본 따라 자동,
 *  vcol·vtone = 영상 색·밝기, null·없음 = 원본 따라(예전에 저장한 기본값엔 없음),
 *  vprof = 프로파일(ProRes·HEVC, 형식에 없는 값이면 기본), vcrf = HEVC·H.264 화질 숫자(없음 = 기본 14) */
export type Out = {
  out: "video" | "frames" | "photos" | "both";
  vfmt: VFmt;
  vbits: number;
  pfmt: string | null;
  pcol: string | null;
  ptone: string | null;
  pbits: number | null;
  vcol?: string | null;
  vtone?: string | null;
  vprof?: string | null;
  vcrf?: number | null;
};
export type OutDefs = { video: Out; photo: Out; dest: string | null }; // dest null = 원본 옆

const AUTO = { pcol: null, ptone: null, pbits: null, vcol: null, vtone: null, vprof: null, vcrf: null };
// 처음 값 = 예전 동작(영상 ProRes, 사진 묶음 원본과 같은 형식, 영상 낱장 TIFF)
export const OUT_DEF: OutDefs = {
  video: { out: "video", vfmt: "prores", vbits: 10, pfmt: "tiff", ...AUTO },
  photo: { out: "photos", vfmt: "prores", vbits: 10, pfmt: null, ...AUTO },
  dest: null,
};

export const PF: [string, string][] = [
  ["JXL", "jxl"],
  ["TIFF", "tiff"],
  ["PNG", "png"],
  ["JPG", "jpg"],
  ["HEIC", "heic"],
  ["AVIF", "avif"],
];
export const VNAME: Record<VFmt, string> = { prores: "ProRes", hevc: "HEVC (H.265)", h264: "H.264" };
// 프로파일(vn-render --video-profile 값 → 이름), 첫째 줄 = 형식마다 고를 수 있는 것
export const VPROF: Record<VFmt, [string, string][]> = {
  prores: [
    ["Proxy", "proxy"],
    ["LT", "lt"],
    ["422", "422"],
    ["HQ", "hq"],
    ["4444", "4444"],
  ],
  hevc: [
    ["Main", "main"],
    ["Main 10", "main10"],
    ["Main 4:2:2 10", "main422-10"],
    ["Main 4:4:4 10", "main444-10"],
  ],
  h264: [["High", "high"]],
};
// 화질 숫자(CRF, 작을수록 좋고 파일 큼) 눈금 — 기본 14 = 예전 고정값
export const CRF_MARKS: [string, number][] = [
  [t("작게", "Small"), 28],
  [t("낮음", "Low"), 23],
  [t("보통", "Medium"), 18],
  [t("높음", "High"), 14],
  [t("최고", "Best"), 10],
];
export const CRF_DEF = 14,
  CRF_MAX = 51;
// 형식이 담을 수 있는 비트(첫째 = 자동) — vn-render photo::format_bits 와 같게
export const FBITS: Record<string, number[]> = { tiff: [16, 8], png: [16, 8], jxl: [16, 8], avif: [10, 8], heic: [10, 8], jpg: [8] };
const MAX_W = 8192,
  MAX_H = 4320; // HEVC·H.264 가 담는 가장 큰 크기

export const defOf = (d: OutDefs, i: Info) => (i.kind === "video" ? d.video : d.photo);

/** 이 원본에서 실제로 저장하는 것(vn-render photo::output_settings·media::video_output 과 같은 규칙) */
export function eff(o: Out, i: Info) {
  const photo = i.kind !== "video";
  const photoOut = photo ? o.out !== "video" : o.out === "frames";
  const withVideo = photo ? o.out !== "photos" : o.out === "video";
  const target = o.pfmt ?? (photo ? i.format : "tiff");
  const fbits = FBITS[target] ?? [16];
  const hdr = i.transfer !== "sdr";
  // 영상 색·밝기: H.264 는 늘 일반, 아니면 고른 것 또는 원본(media::video_output_to 와 같게)
  const vTone = o.vfmt === "h264" ? "sdr" : (o.vtone ?? i.transfer);
  const vCol = o.vfmt === "h264" ? "bt709" : (o.vcol ?? i.primaries);
  // 프로파일: 형식에 없는 값(형식을 바꿈)·없음 = 기본(HEVC 는 예전 비트 칸 따라), HDR 이면 HEVC Main → Main 10(media::video_output_to 와 같게)
  const hevcDef = o.vbits === 8 ? "main" : "main10";
  const picked = VPROF[o.vfmt].some(([, v]) => v === o.vprof) ? o.vprof! : o.vfmt === "prores" ? "hq" : o.vfmt === "hevc" ? hevcDef : "high";
  const vProf = o.vfmt === "hevc" && picked === "main" && vTone !== "sdr" ? "main10" : picked;
  const vb = o.vfmt === "prores" ? 10 : o.vfmt === "h264" ? 8 : vProf === "main" ? 8 : 10;
  const vCrf = o.vfmt === "prores" ? null : (o.vcrf ?? CRF_DEF);
  const pTone = target === "jpg" ? "sdr" : (o.ptone ?? i.transfer);
  const pCol = o.pcol ?? (target === "jpg" && i.primaries === "bt2020" ? "p3" : i.primaries);
  const pBits = o.pbits && fbits.includes(o.pbits) ? o.pbits : fbits[0];
  const big = i.width > MAX_W || i.height > MAX_H;
  return { photo, photoOut, withVideo, target, fbits, hdr, vb, vTone, vCol, vProf, vCrf, pTone, pCol, pBits, big };
}

/** 저장 형식 고르기 칸이 보여 줄 값. info 없으면(환경설정, 원본 모름) 고른 값으로만 어림 — HDR 판단은 고른 밝기로만 */
export function outView(o: Out, photo: boolean, info?: Info | null) {
  const e = info ? eff(o, info) : null;
  if (e) return { e, photoOut: e.photoOut, withVideo: e.withVideo, fbits: e.fbits, prof: e.vProf, crf: e.vCrf };
  const hevc = o.vfmt === "hevc";
  const vHdr = !!o.vtone && o.vtone !== "sdr";
  const own = VPROF[o.vfmt].some(([, v]) => v === o.vprof) ? o.vprof! : null;
  return {
    e,
    photoOut: photo ? o.out !== "video" : o.out === "frames",
    withVideo: photo ? o.out !== "photos" : o.out === "video",
    fbits: o.pfmt ? FBITS[o.pfmt] : [16, 10, 8],
    prof: own ?? (hevc ? (o.vbits === 8 && !vHdr ? "main" : "main10") : o.vfmt === "prores" ? "hq" : "high"),
    crf: hevc || o.vfmt === "h264" ? (o.vcrf ?? CRF_DEF) : null,
  };
}

/** 기본값을 이 원본에 맞춤: 못 담는 조합이면 담을 수 있는 것으로 바꾸고 까닭을 notes 에(저장 탭 노란 줄) */
export function fit(o: Out, i: Info): { o: Out; notes: string[] } {
  const n = { ...o },
    notes: string[] = [];
  const e = eff(n, i);
  if (e.withVideo && n.vfmt !== "prores" && e.big) {
    notes.push(
      t(
        `기본값 ${VNAME[n.vfmt]} 는 8K 까지라 이 원본은 ProRes 로 저장해요.`,
        `The default ${VNAME[n.vfmt]} only goes up to 8K, so this source is saved as ProRes.`,
      ),
    );
    n.vfmt = "prores";
  } else if (e.withVideo && n.vfmt === "h264" && e.hdr && n.vtone !== "sdr") {
    notes.push(t("기본값 H.264 는 HDR 을 못 담아 이 원본은 HEVC 로 저장해요.", "The default H.264 can't hold HDR, so this source is saved as HEVC."));
    n.vfmt = "hevc";
  }
  if (e.photoOut && e.target === "jpg" && e.hdr && n.ptone !== "sdr") {
    notes.push(t("기본값 JPG 는 HDR 을 못 담아 이 원본은 JXL 로 저장해요.", "The default JPG can't hold HDR, so this source is saved as JXL."));
    n.pfmt = "jxl";
  }
  const f = eff(n, i);
  if (f.photoOut && f.pTone !== "sdr" && f.pBits < 10 && f.fbits[0] >= 10) {
    notes.push(
      t(`HDR 은 10비트 이상이 필요해 이 원본은 ${f.fbits[0]}비트로 저장해요.`, `HDR needs 10 bits or more, so this source is saved at ${f.fbits[0]} bits.`),
    );
    n.pbits = null;
  }
  return { o: n, notes };
}

/** 작업 줄에 넣을 저장 칸(vn-render 옵션) */
export function jobFields(o: Out, i: Info): Partial<Job> {
  const e = eff(o, i);
  return {
    format: e.photoOut ? (e.photo ? o.pfmt : e.target) : null,
    video: !e.withVideo ? null : e.photo || o.vfmt !== "prores" ? o.vfmt : null,
    video_bits: e.withVideo && o.vfmt === "hevc" ? e.vb : null,
    video_color: e.withVideo && o.vfmt !== "h264" ? (o.vcol ?? null) : null,
    video_tone: e.withVideo && o.vfmt !== "h264" ? (o.vtone ?? null) : null,
    video_profile: e.withVideo && o.vfmt !== "h264" ? e.vProf : null,
    video_crf: e.withVideo ? e.vCrf : null,
    video_only: e.photo && !e.photoOut,
    photo_color: e.photoOut ? o.pcol : null,
    photo_tone: e.photoOut && e.target !== "jpg" ? o.ptone : null,
    photo_bits: e.photoOut && o.pbits && e.fbits.includes(o.pbits) ? o.pbits : null,
  };
}

/** 작업 줄 요약에 붙일 형식 한 마디 */
export function outLabel(o: Out, i: Info): string {
  const e = eff(o, i);
  const v = vName(o, e);
  if (!e.photoOut) return e.photo ? `${t("영상만", "Video only")} ${v}` : v;
  return `${o.out === "frames" ? t("낱장 ", "Frames: ") : ""}${e.target.toUpperCase()}${e.withVideo ? ` + ${t("영상", "video")} ${v}` : ""}`;
}

/** 영상 형식 + 프로파일 + 비트 한 마디(작업 줄·저장 탭 요약) */
export function vName(o: Out, e: ReturnType<typeof eff>): string {
  const p = VPROF[o.vfmt].find(([, v]) => v === e.vProf)?.[0] ?? "";
  // HEVC 프로파일 이름에 비트가 들어 있음(Main = 8비트)
  return (
    `${VNAME[o.vfmt]} ${o.vfmt === "h264" ? "" : p + " "}${o.vfmt === "hevc" ? (e.vb === 8 ? t("(8비트)", "(8-bit)") : "") : `${e.vb}${t("비트", "-bit")}`}`.trim() +
    (e.vCrf !== null ? ` · ${t("화질", "quality")} ${e.vCrf}` : "")
  );
}
