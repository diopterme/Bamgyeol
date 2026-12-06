// 결과 자리·이름: 저장 탭이 보여 주는 것과 작업 줄에 넣는 것이 같은 규칙을 씀
import type { Info, Settings } from "./api";
import { val, type Defaults } from "./knobdefs";
import { eff, type Out } from "./outdef";

const sep = (p: string) => (p.includes("\\") ? "\\" : "/");
export const dirOf = (p: string) => p.replace(/[\\/]+$/, "").replace(/[\\/][^\\/]*$/, "");

/** 결과 자리: 영상·사진 묶음 영상만(videoOnly) = 원본 옆 "<이름>_denoised.mov"(HEVC·H.264 는 .mp4) 파일 하나,
 *  사진 묶음·영상 낱장(frames) = "<폴더>_denoised" 폴더. parent = 사용자가 고른 곳(없으면 원본 옆) */
export function defaultDest(
  i: Info,
  video: string | null,
  parent?: string,
  as?: { frames?: boolean; videoOnly?: boolean; name?: string; tail?: string },
): string {
  const p = i.path.replace(/[\\/]+$/, "");
  const base = p.slice(Math.max(p.lastIndexOf("/"), p.lastIndexOf("\\")) + 1);
  const name = i.kind === "video" ? base.replace(/\.[^.]+$/, "") : base; // 사진 폴더 이름의 점(날짜 등)은 그대로
  const at = parent ?? dirOf(p);
  const dir = at.replace(/[\\/]+$/, "") + sep(at); // 드라이브 맨 위(D:\ · /)는 끝에 구분자가 이미 있어 두 번 붙지 않게
  const ext = (i.kind !== "video" && !as?.videoOnly) || as?.frames ? "" : video === "hevc" || video === "h264" ? ".mp4" : ".mov";
  return `${dir}${as?.name ?? name + "_denoised" + (as?.tail ?? "")}${ext}`;
}

const STACK_TAG: Record<string, string> = { similar: "fine", reject: "strong", mean: "mean", echo: "echo" };
const ALIGN_TAG: Record<string, string> = { sky: "star", local: "motion", none: "noalign" };

/** 기본 결과 이름 꼬리: 섞는 방식·장 수·맞추는 방법·저장 형식 비트, 예 "_fine_7f_star_prores_10bit" */
export function nameTail(S: Settings, D: Defaults, o: Out, i: Info): string {
  const stack = String(val(S, D, "stack")),
    align = String(val(S, D, "align"));
  const e = eff(o, i);
  const fmt = e.photoOut ? `${e.target}_${e.pBits}bit` : `${o.vfmt}_${e.vb}bit`; // h264 8비트가 "h2648" 로 붙지 않게 나눔
  const mix = stack === "none" ? ["nostack"] : [STACK_TAG[stack] ?? stack, `${val(S, D, "window")}f`, ALIGN_TAG[align] ?? align];
  return "_" + [...mix, fmt].join("_");
}
