// 화면이 엔진과 따로 적은 규칙(저장 형식·찾는 거리·네모 크기)을 대조 표 rust/tests/ui_rules.json 과 비교.
// 엔진 쪽은 같은 표를 rust `cargo test --test ui_rules`·lab `check_all.py` 가 봄. 실행: npm run check:rules
import { readFileSync } from "node:fs";
import { eff, jobFields, OUT_DEF, type Out } from "../src/outdef.ts";
import { NB_MIN_BOX, reachAuto } from "../src/knobdefs.ts";
import type { Info } from "../src/api.ts";

type Case = {
  name: string;
  info: Pick<Info, "kind" | "width" | "height" | "bits" | "primaries" | "transfer" | "format">;
  o: Partial<Out>;
  job: Record<string, unknown>;
  photo: Record<string, unknown> | null;
  video: Record<string, unknown> | null;
};
const table = JSON.parse(readFileSync(new URL("../../rust/tests/ui_rules.json", import.meta.url), "utf8"));
const JOB_KEYS = ["format", "video", "video_bits", "video_color", "video_tone", "video_profile", "video_crf", "photo_color", "photo_tone", "photo_bits"];
const bad: string[] = [];
const same = (what: string, want: unknown, got: unknown) => {
  if (JSON.stringify(want) !== JSON.stringify(got)) bad.push(`${what}: 표 ${JSON.stringify(want)} ↔ 화면 ${JSON.stringify(got)}`);
};

for (const c of table.out as Case[]) {
  const info: Info = { path: "", name: "", frames: 100, fps: 30, matrix: "bt709", untagged: [], ...c.info };
  const o: Out = { ...OUT_DEF.photo, pfmt: null, vbits: 10, ...c.o } as Out;
  const e = eff(o, info);
  const job = jobFields(o, info) as Record<string, unknown>;
  same(`${c.name} 작업 옵션`, Object.fromEntries(JOB_KEYS.map(k => [k, c.job[k] ?? null])), Object.fromEntries(JOB_KEYS.map(k => [k, job[k] ?? null])));
  same(`${c.name} 사진`, c.photo, e.photoOut ? { target: e.target, primaries: e.pCol, transfer: e.pTone, bits: e.pBits } : null);
  same(`${c.name} 영상`, c.video, e.withVideo ? { target: o.vfmt, bits: e.vb, primaries: e.vCol, transfer: e.vTone, profile: e.vProf, crf: e.vCrf } : null);
}
for (const r of table.reach as { s: Record<string, unknown>; reach: number }[])
  same(
    `찾는 거리 ${JSON.stringify(r.s)}`,
    r.reach,
    reachAuto(k => r.s[k]),
  );
same("네모 최소 크기", table.nb_min_box, NB_MIN_BOX);

if (bad.length) {
  console.error("화면 규칙이 대조 표와 다름(엔진을 일부러 바꿨으면 화면과 표를 같이 고칠 것):\n" + bad.join("\n"));
  process.exit(1);
}
console.log(`화면 규칙 = 대조 표(저장 형식 ${table.out.length}·찾는 거리 ${table.reach.length}·네모 크기)`);
