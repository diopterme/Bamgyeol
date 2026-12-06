// 손잡이 표(자리·이름·순서). 값은 엔진 값 그대로 보관(설정 표 schema 의 key).
// t: seg 고르기 | sw 켬/끔 | sl 막대 | swsl 켬/끔 + 막대(끔 = off 값) | auto 자동 + 막대(자동 = 값을 안 보냄) | tri 크기별 3개
import type { SchemaKey, Settings } from "./api";
import { t } from "./i18n.ts";

export type Knob = {
  k: string;
  g: number | "align" | "jxl" | "jpg" | "heic" | "avif" | "set" | "hide"; // 숫자 = 섞기 탭 서랍(GROUPS), align = 정렬 탭, set = 환경설정, hide = 화면에 안 둠(값은 그대로)
  easy?: boolean; // 서랍 앞(늘 보임), 아니면 "세부 N개 더 보기" 안
  n: string;
  l: string;
  lv?: (v: unknown) => string; // 고른 값마다 다른 설명(있으면 l 대신)
  t: "seg" | "sw" | "sl" | "swsl" | "auto" | "tri";
  o?: [string, unknown][]; // seg: [이름, 엔진 값]
  vals?: [unknown, unknown]; // sw: [끔, 켬] 엔진 값(기본 false/true)
  min?: number;
  max?: number;
  st?: number; // 막대(화면 단위)
  scale?: number; // 화면 값 = 엔진 값 × scale (% 손잡이)
  on?: number; // swsl: 켤 때 시작 값(화면 단위)
  off?: number; // swsl: 끔 = 이 엔진 값
  f?: (v: number) => string;
  sub?: string; // 세부 안 소제목
  when?: [(v: (k: string) => unknown) => boolean, string]; // 지금 상관있을 때 · 아닐 때 흐린 줄에 쓸 이유
  pair?: boolean; // 정렬·섞기 짝에 딸린 손잡이: 고른 짝에 안 쓰이면 흐린 줄 없이 숨김
  autoOf?: (v: (k: string) => unknown) => number; // auto: 자동일 때 값(없으면 다듬기 세기 자동 값)
  cost?: string; // 시간 드는 것(노란 표)
  final?: boolean; // 완성본에만 보임(파란 표)
  sm?: (v: unknown) => string; // 접힌 서랍 머리 요약
};

const pct = (v: number) => Math.round(v) + "%";
const f1 = (v: number) => v.toFixed(1);
const f2 = (v: number) => v.toFixed(2);
const onOff = (n: string) => (v: unknown) => `${n} ${v ? t("켬", "on") : t("끔", "off")}`;

// 결과 기준 서랍(정렬은 2 정렬 탭에). 0 = 만들 것(결과 종류, 늘 열림)
export const GROUPS = [
  t("만들 것", "Output"),
  t("섞기", "Blend"),
  t("깜빡임", "Flicker"),
  t("별·잡티", "Stars · specks"),
  t("한 장 다듬기·결", "Single-frame smoothing · texture"),
];

// 엔진과 같은 값·식 — 대조 표 rust/tests/ui_rules.json(npm run check:rules)
export const NB_MIN_BOX = 64; // 손으로 재는 네모 최소 크기(엔진 preview.h NB_MIN_BOX)
/** 찾는 거리 자동 = 엔진 localReach(flow.cpp) + span(pipeline.cpp): 가장 먼 이웃까지 장당 14픽셀, 최소 28.
 *  창 = 밝기·색(섬세하게일 때만) 중 큰 쪽, 잔상은 지나간 쪽만이라 2·장 수 − 1 */
export function reachAuto(v: (k: string) => unknown) {
  const w = v("window") as number,
    stack = v("stack");
  const span = stack === "echo" ? 2 * w - 1 : Math.max(w, stack === "similar" ? (v("chroma_window") as number) : 0);
  return Math.max(28, 14 * Math.floor((span - 1) / 2));
}

const SIMILAR: Knob["when"] = [v => v("stack") === "similar", t("섬세하게일 때만", "Fine mode only")];
const REJECT: Knob["when"] = [v => v("stack") === "reject", t("강하게일 때만", "Strong mode only")];
const ECHO: Knob["when"] = [v => v("stack") === "echo", t("잔상일 때만", "Echo mode only")];
const LOCAL: Knob["when"] = [v => v("align") === "local", t("움직임 정렬일 때만", "Motion align only")];
const SKY: Knob["when"] = [v => v("align") === "sky", t("별 정렬일 때만", "Star align only")];
// 별을 안 맞춘 채 잡티를 찾으면 움직인 별을 잡티로 보고 지움(별 정렬 없이 별 67% 지움, 별 정렬 4%)
const SKY_ALIGN: Knob["when"] = [v => v("align") === "sky", t("별 정렬일 때만 써요. 아니면 별이 지워져요", "Star align only. Otherwise stars get erased")];
const STACK_HOW: Record<string, string> = {
  similar: t(
    "곳마다 지금 장과 같다고 볼 만한 장만 골라 섞어요. 별과 움직이는 불빛을 그대로 둬요",
    "At each spot, blends only frames that match the current frame. Keeps stars and moving lights as they are",
  ),
  reject: t("모든 장을 섞어요. 비행기나 차 불빛처럼 튀는 값은 깎은 뒤 섞어요", "Blends all frames. Clips outliers like plane or car lights first"),
  mean: t("모든 장을 똑같이 섞어요. 가장 빨라요. 움직이는 불빛은 옅게 남아요", "Blends all frames equally. Fastest. Moving lights leave faint traces"),
  echo: t(
    "지금 장에 지나간 장을 옅게 겹쳐요. 불빛이 지나온 길에 꼬리가 생겨요",
    "Layers past frames faintly over the current frame. Lights leave a tail along their path",
  ),
};
const FLICK: Knob["when"] = [v => !!v("flicker") || !!v("flicker_local"), t("깜빡임 잡기를 켜면", "When flicker removal is on")];
const FLOCAL: Knob["when"] = [v => !!v("flicker_local"), t("부분 깜빡임을 켜면", "When local flicker is on")];
const SPATIAL: Knob["when"] = [v => v("spatial") === "pyramid", t("한 장 다듬기를 켜면", "When single-frame smoothing is on")];

export const KNOBS: Knob[] = [
  {
    k: "stack",
    g: 1,
    easy: true,
    n: t("섞기 방식", "Blend mode"),
    t: "seg",
    o: [
      [t("섬세하게", "Fine"), "similar"],
      [t("강하게", "Strong"), "reject"],
      [t("평균", "Average"), "mean"],
      [t("잔상", "Echo"), "echo"],
    ],
    l: "",
    lv: v => STACK_HOW[v as string] ?? "",
    sm: v => K.stack.o!.find(o => o[1] === v)?.[0] ?? String(v),
  },
  {
    k: "window",
    g: 1,
    easy: true,
    n: t("겹칠 장 수", "Frames to stack"),
    t: "sl",
    min: 3,
    max: 15,
    st: 2,
    f: v => t(v + "장", v + " frames"),
    l: t("많을수록 노이즈가 줄고 시간이 늘어나요", "More frames means less noise and longer processing"),
    sm: v => t(v + "장", v + " frames"),
  },
  {
    k: "strength",
    g: 1,
    easy: true,
    n: t("'같다'고 볼 범위", "'Same' range"),
    t: "sl",
    min: 0.5,
    max: 6,
    st: 0.1,
    f: f1,
    when: SIMILAR,
    pair: true,
    l: t("크면 더 섞어요. 노이즈는 줄지만 잔상이 생길 수 있어요", "Higher blends more. Less noise, but ghosting can appear"),
  },
  {
    k: "luma_amount",
    g: 4,
    easy: true,
    n: t("다듬기 세기", "Smoothing strength"),
    t: "auto",
    min: 0,
    max: 3,
    st: 0.1,
    f: f1,
    l: t("원본 종류에 맞춰 자동으로 정해요. 영상은 1.0, RAW 는 0.5예요", "Set automatically for the source type. 1.0 for video, 0.5 for RAW"),
  },
  {
    k: "chroma_window",
    g: 1,
    n: t("색만 더 많은 장 섞기", "Blend more frames for color"),
    t: "swsl",
    min: 7,
    max: 15,
    st: 2,
    on: 9,
    off: 0,
    f: v => t(v + "장", v + " frames"),
    when: SIMILAR,
    pair: true,
    cost: t("시간 약 1.5배", "About 1.5× time"),
    l: t("색 얼룩이 줄어요", "Reduces color blotches"),
  },
  {
    k: "ghost_cut",
    g: 1,
    n: t("불빛 잔상 끊기", "Cut light ghosting"),
    t: "swsl",
    min: 1,
    max: 6,
    st: 0.1,
    on: 2,
    off: 0,
    f: v => f1(v) + t("배", "×"),
    when: SIMILAR,
    pair: true,
    l: t(
      "켜면 '같다' 범위의 이 배수보다 더 다른 곳은 섞지 않아요. 차 불빛과 구름이 그런 곳이에요. 값이 작을수록 더 많이 끊어요. 구름 잔상은 줄지만, 한 장에만 비친 불빛 가장자리에 색 얼룩이 생겨요",
      "When on, spots that differ by more than this multiple of the 'same' range are not blended, like car lights and clouds. Lower values cut more. Cloud ghosting drops, but color blotches appear at the edges of lights seen in only one frame",
    ),
  },
  {
    k: "light_match",
    g: 1,
    n: t("구름 경계 자글자글 줄이기", "Reduce grain at cloud edges"),
    t: "swsl",
    min: 4,
    max: 32,
    st: 4,
    on: 8,
    off: 0,
    f: v => t(v + "픽셀 칸", v + " px cells"),
    when: SIMILAR,
    pair: true,
    l: t(
      "섞기 전에 앞뒤 장의 밝기를 이 크기의 칸마다 지금 장에 맞춰요. 밝기가 조금 바뀐 구름도 고르게 섞여요. 대신 흐르는 구름의 잔상이 조금 늘어나요",
      "Before blending, matches neighboring frames' brightness to the current frame in cells of this size. Clouds with small brightness changes blend evenly. Drifting clouds leave a little more ghosting",
    ),
  },
  {
    k: "even_denoise",
    g: 1,
    n: t("덜 지워진 곳 더 다듬기", "Smooth leftover noise"),
    t: "swsl",
    min: 1.5,
    max: 5,
    st: 0.5,
    on: 3,
    off: 0,
    f: v => t("최대 " + f1(v) + "배", "Up to " + f1(v) + "×"),
    when: SIMILAR,
    pair: true,
    l: t(
      "구역마다 남은 노이즈를 재요. 호수나 구름 경계처럼 많이 남은 곳을 이 배수까지 더 지워요",
      "Measures leftover noise in each area. Where a lot is left, like lakes or cloud edges, removes up to this multiple more",
    ),
  },
  {
    k: "reject_k",
    g: 1,
    n: t("튀는 값 깎는 기준", "Outlier clipping threshold"),
    t: "sl",
    min: 1.5,
    max: 6,
    st: 0.5,
    f: v => f1(v) + t("배", "×"),
    when: REJECT,
    pair: true,
    l: t(
      "보통 노이즈 크기의 이 배수보다 더 튄 값을 깎아요. 값이 작을수록 더 많이 깎고, 노이즈는 덜 줄어요. 값이 크면 평균 방식과 비슷해져요",
      "Clips values that stand out by more than this multiple of the usual noise. Lower values clip more and remove less noise. High values behave like Average",
    ),
  },
  {
    k: "echo_decay",
    g: 1,
    easy: true,
    n: t("잔상 길이", "Echo length"),
    t: "sl",
    min: 0.3,
    max: 1,
    st: 0.05,
    f: v => (v as number).toFixed(2),
    when: ECHO,
    pair: true,
    l: t(
      "한 장 지날 때마다 이 배로 옅게 겹쳐요. 값이 크면 꼬리가 길고 진해져요",
      "Each older frame is layered fainter by this factor. Higher values give longer, stronger tails",
    ),
  },
  {
    k: "echo_lights",
    g: 1,
    easy: true,
    n: t("밝은 부분만", "Lights only"),
    t: "sw",
    when: ECHO,
    pair: true,
    l: t(
      "끄면 지나간 장을 옅게 해서 같이 놓고 자리마다 가장 밝은 것만 남겨요. 켜면 지나간 장에서 밝은 부분만 떼어 겹쳐요. 켜면 노이즈가 조금 적지만 더 느려요",
      "Off: fades past frames, lays them together and keeps only the brightest at each spot. On: takes only the bright parts of past frames and layers them. On gives a little less noise but is slower",
    ),
  },
  {
    k: "echo_clean",
    g: 1,
    easy: true,
    n: t("섬세 모드", "Fine mode"),
    t: "sw",
    when: ECHO,
    pair: true,
    l: t(
      "켜면 노이즈도 지우고 꼬리를 붙여요. 끄면 노이즈는 그대로 두고 꼬리만 붙여요. 끄면 더 빨라요",
      "On: removes noise and adds tails. Off: leaves noise as is and adds tails only. Off is faster",
    ),
  },
  {
    k: "spatial",
    g: 4,
    sub: t("한 장 다듬기", "Single-frame smoothing"),
    n: t("한 장 다듬기 켜기", "Single-frame smoothing"),
    t: "sw",
    vals: ["none", "pyramid"],
    l: t("끄면 여러 장 겹치기만 해요", "Off: only stacks frames"),
  },
  {
    k: "chroma_amount",
    g: 4,
    sub: t("한 장 다듬기", "Single-frame smoothing"),
    n: t("색 다듬기 세기", "Color smoothing strength"),
    t: "sl",
    min: 0,
    max: 3,
    st: 0.1,
    f: f1,
    when: SPATIAL,
    l: t("색 노이즈만 따로 다듬어요", "Smooths color noise separately"),
  },
  {
    k: "flicker",
    g: 2,
    easy: true,
    n: t("화면 전체 깜빡임 잡기", "Remove global flicker"),
    t: "sw",
    l: t("장마다 화면 전체 밝기가 출렁이는 것을 고르게 맞춰요", "Evens out whole-frame brightness swings between frames"),
    sm: onOff(t("전체", "Global")),
  },
  {
    k: "flicker_local",
    g: 2,
    easy: true,
    n: t("부분 깜빡임 잡기", "Remove local flicker"),
    t: "sw",
    l: t("화면을 칸으로 나눠 칸마다 따로 맞춰요", "Splits the frame into cells and evens each cell separately"),
    sm: onOff(t("부분", "Local")),
  },
  {
    k: "flicker_window",
    g: 2,
    n: t("평균 낼 앞뒤 장 수", "Frames to average"),
    t: "sl",
    min: 3,
    max: 31,
    st: 2,
    f: v => t(v + "장", v + " frames"),
    when: FLICK,
    l: t(
      "클수록 밝기가 더 매끈하게 이어져요. 대신 진짜 밝기 변화를 늦게 따라가요",
      "Higher values give smoother brightness, but real brightness changes are followed more slowly",
    ),
  },
  {
    k: "flicker_cells",
    g: 2,
    n: t("부분 깜빡임 칸 수", "Local flicker cells"),
    t: "sl",
    min: 2,
    max: 64,
    st: 1,
    f: v => t(v + "칸", v + " cells"),
    when: FLOCAL,
    l: t("가로 칸 수예요. 세로 칸 수는 화면 비율에 맞춰 정해요", "Number of cells across. Rows follow the frame's aspect ratio"),
  },
  {
    k: "real_change",
    g: 2,
    n: t("진짜 변화로 볼 기준", "Real change threshold"),
    t: "swsl",
    min: 1,
    max: 100,
    st: 1,
    scale: 100,
    on: 10,
    off: 0,
    f: pct,
    when: FLOCAL,
    l: t("가로등이 켜진 칸처럼 이보다 크게 바뀐 칸은 고치지 않아요", "Cells that change more than this, like a streetlight turning on, are left alone"),
  },
  {
    k: "flicker_limit",
    g: 2,
    n: t("튄 한 장 막기", "Block single-frame jumps"),
    t: "swsl",
    min: 1,
    max: 50,
    st: 1,
    scale: 100,
    on: 10,
    off: 0,
    f: pct,
    when: FLICK,
    l: t("차 불빛처럼 빨리 바뀌는 장면에서 출렁임을 막아요", "Prevents swings in fast-changing scenes like car lights"),
  },
  {
    k: "flicker_again",
    g: 2,
    n: t("깜빡임 한 번 더 잡기", "Second flicker pass"),
    t: "sw",
    when: FLICK,
    cost: t("시간 약 1.6배", "About 1.6× time"),
    final: true,
    l: t(
      "완성본 전체에서 밝기를 다시 재서 고쳐요. 미리보기에는 안 보여요. 땅 깜빡임이 더 줄어요",
      "Measures brightness again across the final output and corrects it. Not visible in the preview. Reduces ground flicker further",
    ),
  },
  {
    k: "star_boost",
    g: 3,
    easy: true,
    n: t("별 밝게", "Brighten stars"),
    t: "sl",
    min: 1,
    max: 3,
    st: 0.1,
    f: v => (v === 1 ? t("끔", "Off") : f1(v) + t("배", "×")),
    l: t("값이 클수록 별이 밝아지고 바탕 노이즈도 조금 늘어요", "Higher values brighten stars and add a little background noise"),
    sm: v => t("별 ", "Stars ") + (v === 1 ? t("끔", "off") : f1(v as number) + t("배", "×")),
  },
  {
    k: "dust",
    g: 3,
    easy: true,
    n: t("잡티 지우기", "Remove specks"),
    t: "sw",
    when: SKY_ALIGN,
    l: t("별똥별, 비행기, 먼지를 지워요", "Removes meteors, planes and dust"),
    sm: onOff(t("잡티", "Specks")),
  },
  {
    k: "dust_mode",
    g: 3,
    n: t("잡티 찾기 방식", "Speck detection"),
    t: "seg",
    o: [
      [t("꼼꼼하게", "Careful"), "careful"],
      [t("빠르게", "Fast"), "fast"],
    ],
    when: [v => !!v("dust"), t("잡티 지우기를 켜면", "When Remove specks is on")],
    l: t("꼼꼼하게는 잘못 짚는 일이 적어요. 걸리는 시간은 같아요", "Careful makes fewer mistakes. Takes the same time"),
  },
  {
    k: "dark_fill",
    g: 3,
    n: t("어두운 점 메우기", "Fill dark spots"),
    t: "seg",
    o: [
      [t("끔", "Off"), 0],
      [t("보통", "Normal"), 3],
      [t("세게", "Strong"), 2.5],
    ],
    cost: t("시간 약 1.5배", "About 1.5× time"),
    l: t("하늘의 까만 점을 메워요", "Fills black dots in the sky"),
  },
  {
    k: "amount",
    g: 4,
    sub: t("결", "Texture"),
    n: t("원본과 섞기", "Mix with original"),
    t: "sl",
    min: 0,
    max: 100,
    st: 5,
    scale: 100,
    f: pct,
    when: SPATIAL,
    l: t("0% 는 원본 그대로, 100% 는 다 지운 거예요", "0% keeps the original, 100% removes everything"),
  },
  {
    k: "edges",
    g: 4,
    sub: t("결", "Texture"),
    n: t("선·결 지키기", "Keep lines and texture"),
    t: "sl",
    min: 0,
    max: 1,
    st: 0.05,
    f: f2,
    when: SPATIAL,
    l: t("선이 더 남지만 노이즈도 더 남아요", "Keeps more lines, but also more noise"),
  },
  {
    k: "sharpen",
    g: 4,
    sub: t("결", "Texture"),
    n: t("또렷하게", "Sharpen"),
    t: "sl",
    min: 0,
    max: 1,
    st: 0.05,
    f: f2,
    when: SPATIAL,
    l: t("다듬은 뒤 윤곽을 조금 더 또렷하게 해요", "Makes outlines a little sharper after smoothing"),
  },
  {
    k: "grain",
    g: 4,
    sub: t("결", "Texture"),
    n: t("질감 남기기", "Keep grain"),
    t: "sl",
    min: 0,
    max: 1,
    st: 0.05,
    f: f2,
    when: SPATIAL,
    l: t("아주 고운 결을 조금 남겨요", "Keeps a little very fine texture"),
  },
  {
    k: "by_size",
    g: 4,
    sub: t("결", "Texture"),
    n: t("크기별 세기", "Strength by size"),
    t: "tri",
    min: 0,
    max: 3,
    st: 0.1,
    f: f1,
    when: SPATIAL,
    l: t("고운, 중간, 굵은 노이즈의 세기를 따로 정해요", "Sets the strength for fine, medium and coarse noise separately"),
  },
  {
    k: "align",
    g: "align",
    easy: true,
    n: t("정렬 방식", "Alignment"),
    t: "seg",
    o: [
      [t("별 정렬", "Star align"), "sky"],
      [t("움직임 정렬", "Motion align"), "local"],
    ],
    sm: v => ALIGN_NAME[v as string] ?? String(v),
    lv: v =>
      v === "local"
        ? t("조각마다 따로 맞춰요", "Aligns each patch separately")
        : t("별을 따라 하늘만 맞춰요. 땅은 그대로 둬요", "Follows the stars and aligns only the sky. Leaves the ground as is"),
    l: t("구름, 나무, 카메라가 움직이면 움직임 정렬을 골라요. 조금 느려요", "If clouds, trees or the camera move, choose Motion align. A bit slower"),
  },
  {
    k: "local_reach",
    g: "align",
    n: t("찾는 거리", "Search distance"),
    t: "auto",
    min: 8,
    max: 124,
    st: 4,
    f: v => t(v + "픽셀", v + " px"),
    when: LOCAL,
    pair: true,
    autoOf: reachAuto,
    l: t(
      "조각과 닮은 자리를 얼마나 멀리까지 찾을지 정해요. 자동이면 겹칠 장 수에 맞춰요. 크면 빨리 움직이는 것도 따라가요. 대신 조금 느려지고 엉뚱한 자리를 잡을 수 있어요",
      "How far to search for a spot that matches each patch. Auto follows frames to stack. Higher values follow fast movement, but are a bit slower and can lock onto the wrong spot",
    ),
  },
  {
    k: "local_still",
    g: "align",
    n: t("가만히 두는 정도", "Stillness"),
    t: "sl",
    min: 0,
    max: 10,
    st: 1,
    f: v => v + "%",
    when: LOCAL,
    pair: true,
    l: t(
      "밀어 본 자리가 이만큼 넘게 더 잘 맞아야 조각을 밀어요. 크면 빈 하늘과 땅이 노이즈 때문에 흔들리지 않아요. 작으면 작은 움직임까지 따라가요",
      "A patch moves only if the shifted spot matches better by more than this. Higher keeps empty sky and ground from wobbling with noise. Lower follows even small movement",
    ),
  },
  {
    k: "sky_hold",
    g: "align",
    n: t("하늘 움직임", "Sky motion"),
    t: "seg",
    o: [
      [t("장마다 맞추기", "Per frame"), false],
      [t("한 번 재서 고정", "Measure once"), true],
    ],
    when: SKY,
    pair: true,
    l: t(
      "한 번 재서 고정은 별이 잘 보이는 장에서 하늘이 도는 만큼을 한 번 재요. 그 값으로 영상 내내 하늘을 옮겨요. 구름이 끼거나 해 질 녘, 새벽처럼 별이 안 보일 때도 옮겨요",
      "Measure once measures how far the sky turns on a frame with clear stars, then moves the sky by that amount for the whole video. It moves the sky even when stars are hidden, like under clouds, at dusk or at dawn",
    ),
  },
  {
    k: "star_keep",
    g: "hide",
    n: t("별 지키기", "Protect stars"),
    t: "sl",
    min: 0,
    max: 1,
    st: 0.05,
    f: v => (v ? f2(v) : t("끔", "Off")),
    l: t("실제 사진에선 효과가 거의 없었어요", "Had almost no effect on real photos"),
  },
  {
    k: "device",
    g: "set",
    n: t("계산 장치", "Compute device"),
    t: "seg",
    o: [
      ["GPU", "gpu"],
      ["CPU", "cpu"],
      [t("둘 다", "Both"), "both"],
    ],
    l: t("GPU 가 없으면 CPU 로 계산해요", "Uses the CPU if there is no GPU"),
  },
  // 저장·작업 탭 형식별(세부, 고른 형식 것만)
  {
    k: "jxl_distance",
    g: "jxl",
    n: t("화질 (작을수록 좋음)", "Quality (lower is better)"),
    t: "sl",
    min: 0,
    max: 15,
    st: 0.1,
    f: v => (v === 0 ? t("손실 없음", "Lossless") : f1(v)),
    l: t("0 이면 손실이 없어요. 클수록 파일이 작아지고 화질이 떨어져요", "0 is lossless. Higher values make smaller files with lower quality"),
  },
  {
    k: "jxl_effort",
    g: "jxl",
    n: t("저장 꼼꼼함", "Encoding effort"),
    t: "sl",
    min: 1,
    max: 9,
    st: 1,
    f: v => String(v),
    l: t(
      "클수록 원본에 아주 조금 더 가깝고 파일이 커지며 오래 걸려요. 7 은 4 보다 시간이 약 2~3배 걸려요",
      "Higher values get very slightly closer to the source, make larger files and take longer. 7 takes about 2 to 3 times as long as 4",
    ),
  },
  {
    k: "jpg_quality",
    g: "jpg",
    n: t("화질", "Quality"),
    t: "sl",
    min: 1,
    max: 100,
    st: 1,
    f: v => String(v),
    l: t("클수록 화질이 좋고 파일이 커져요", "Higher values give better quality and larger files"),
  },
  {
    k: "heic_quality",
    g: "heic",
    n: t("화질", "Quality"),
    t: "sl",
    min: 1,
    max: 100,
    st: 1,
    f: v => String(v),
    l: t("클수록 화질이 좋고 파일이 커져요", "Higher values give better quality and larger files"),
  },
  {
    k: "avif_crf",
    g: "avif",
    n: t("화질 손실 (작을수록 좋음)", "Quality loss (lower is better)"),
    t: "sl",
    min: 0,
    max: 63,
    st: 1,
    f: v => String(v),
    l: t("클수록 파일이 작아지고 화질이 떨어져요", "Higher values make smaller files with lower quality"),
  },
  {
    k: "avif_speed",
    g: "avif",
    n: t("저장 속도 (클수록 빠름)", "Encoding speed (higher is faster)"),
    t: "sl",
    min: 0,
    max: 8,
    st: 1,
    f: v => String(v),
    l: t("1 은 6 보다 시간이 약 7배 걸려요. 크기와 화질은 거의 같아요", "1 takes about 7 times as long as 6. Size and quality are nearly the same"),
  },
];
export const ALIGN_NAME: Record<string, string> = {
  sky: t("별 정렬", "Star align"),
  local: t("움직임 정렬", "Motion align"),
  none: t("정렬 안 함", "No alignment"),
};
export const K: Record<string, Knob> = Object.fromEntries(KNOBS.map(x => [x.k, x]));

/** 미리보기 결과와 상관없는 손잡이(저장·장치) — 바뀌어도 미리보기를 다시 안 부름 */
export const NO_PREVIEW = new Set(["jxl_distance", "jxl_effort", "jpg_quality", "heic_quality", "avif_crf", "avif_speed", "deband", "flicker_again"]);
/** 미리보기에 보낼 설정: 결과와 상관없는 손잡이는 빼서(바뀌어도 다시 계산 안 하게) */
export const forPreview = (S: Settings) => Object.fromEntries(Object.entries(S).filter(([k]) => !NO_PREVIEW.has(k)));

export type Defaults = Record<string, unknown>;
export const defaultsOf = (schema: SchemaKey[]): Defaults => Object.fromEntries(schema.map(s => [s.key, s.default]));

const same = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);

/** 값 하나 바꾼 새 설정(기본값과 같으면 뺌 → 바꾼 값만 남김) */
export function setKey(S: Settings, D: Defaults, k: string, v: unknown): Settings {
  const { [k]: _, ...rest } = k === "align" && (v ?? D.align) !== "sky" ? setKey(S, D, "dust", undefined) : S;
  return v === undefined || same(v, D[k]) ? rest : { ...rest, [k]: v };
}
export const val = (S: Settings, D: Defaults, k: string) => (k in S ? S[k] : D[k]);
export const isChanged = (S: Settings, k: string) => k in S;
export const advChanged = (S: Settings) => KNOBS.filter(x => !x.easy && x.k in S);

/** 화면 값(막대 위치) ↔ 엔진 값 */
export const toUi = (x: Knob, v: number) => v * (x.scale ?? 1);
export const toEngine = (x: Knob, v: number) => +(v / (x.scale ?? 1)).toFixed(6);

export function summary(S: Settings, D: Defaults): string {
  const stack = K.stack.o!.find(o => o[1] === val(S, D, "stack"))?.[0] ?? String(val(S, D, "stack"));
  const parts = [`${ALIGN_NAME[val(S, D, "align") as string] ?? ""} · ${stack} ${val(S, D, "window")}${t("장", " frames")}`];
  if (val(S, D, "dust")) parts.push(t("잡티 지우기", "Remove specks"));
  if (val(S, D, "flicker_again")) parts.push(t("깜빡임 한 번 더", "Second flicker pass"));
  if ((val(S, D, "star_boost") as number) > 1) parts.push(`${t("별 밝게", "Brighten stars")} ${(val(S, D, "star_boost") as number).toFixed(1)}${t("배", "×")}`);
  const n = advChanged(S).length;
  if (n) parts.push(t(`세부 ${n}개 바꿈`, `${n} details changed`));
  return parts.join(" · ");
}
