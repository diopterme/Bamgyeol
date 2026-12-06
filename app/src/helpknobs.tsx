// 3 섞기·미리보기 ⓘ 카드 표(사진으로 되면 사진, 설명이 어려우면 애니메이션).
// 사진 = 진짜 렌더(lab/make_help_pics.py), 대본 = helpmix.ts·helptools.ts. 사진 글은 한 줄, 맨 아래 글은 언제 쓰는지만.
import type { ReactNode } from "react";
import { Shots, Story } from "./helppics";
import type { Chapter } from "./helpstories";
import { flkAgainCh, flkCellsCh, flkLimitCh, flkPartCh, flkWholeCh, flkWindowCh, ghostCh, rangeCh, realChangeCh, rejectCh, stackCh } from "./helpmix";
import { dustModeCh, timelineCh, viewCh } from "./helptools";
import { reachCh, stillCh } from "./helpalign";

export type Help = { title: string; pic: ReactNode; text?: ReactNode };
const anim = (chapters: Chapter[], h = 340) => <Story chapters={chapters} h={h} />;
const FRAME = 405;

export const KNOB_HELP: Record<string, Help> = {
  // ---- 섞기 ----
  stack: {
    title: "섞기 방식",
    pic: anim(stackCh),
    text: (
      <div>
        보통은 <b>섬세하게</b>를 써요. 움직이는 불빛이 없고 빨리 끝내고 싶으면 <b>평균</b>을 써요.
      </div>
    ),
  },
  window: {
    title: "겹칠 장 수",
    pic: (
      <Shots
        items={[
          ["3장", "win_3"],
          ["7장 (기본)", "win_7"],
          ["15장", "win_15"],
        ]}
        note="겹치는 장이 많을수록 노이즈가 줄어요."
      />
    ),
    text: <div>15장씩 겹치면 7장씩보다 시간이 약 1.9배 걸려요.</div>,
  },
  strength: {
    title: "'같다'고 볼 범위",
    pic: anim(rangeCh),
    text: <div>기본값은 2.0이에요. 그림 속 사진은 0.5(좁게)와 6(넓게)으로 실제로 만든 결과예요.</div>,
  },
  chroma_window: {
    title: "색만 더 많은 장 섞기",
    pic: (
      <Shots
        items={[
          ["끔", "chroma_off"],
          ["15장", "chroma_on"],
        ]}
        note="보라색과 누런색 얼룩이 줄어요. 차이가 보이게 사진의 색을 2.5배 진하게 했어요."
      />
    ),
    text: <div>시간은 약 1.5배 걸려요.</div>,
  },
  ghost_cut: { title: "불빛 잔상 끊기", pic: anim(ghostCh), text: <div>값이 작을수록 더 많이 끊어요. 기본은 꺼 둬요.</div> },
  light_match: {
    title: "구름 경계 자글자글 줄이기",
    pic: (
      <>
        <Shots items={[["구름 가장자리", "cloud_where"]]} ratio="1102 / 250" />
        <Shots
          items={[
            ["끔", "cloud_off"],
            ["켬", "cloud_on"],
          ]}
          note="구름은 장마다 밝기가 조금씩 달라요. 끄면 섞이는 곳과 안 섞이는 곳이 갈려 자글자글해요. 켜면 밝기를 먼저 맞춰서 고르게 섞여요."
        />
      </>
    ),
    text: (
      <div>
        사진은 아래 '덜 지워진 곳 더 다듬기'를 끄고 만들었어요. 기본 상태처럼 그것까지 켜면 이 손잡이를 끈 쪽이 조금 더 매끈해요. 켠 쪽은 희미한 별이 더 남아요.
        켜면 흐르는 구름 잔상이 조금 늘어요. 기본은 꺼 둬요.
      </div>
    ),
  },
  even_denoise: {
    title: "덜 지워진 곳 더 다듬기",
    pic: (
      <>
        <Shots items={[["물에 비친 불빛", "ed_where"]]} ratio="1102 / 250" />
        <Shots
          items={[
            ["끔", "ed_off"],
            ["켬 (기본)", "ed_on"],
          ]}
          note="겹친 뒤에도 노이즈가 많이 남은 곳이 있어요. 그런 곳만 골라 더 지워요."
        />
      </>
    ),
    text: <div>값은 더 지우는 세기의 최대 배수예요. 차이는 물과 구름 가장자리에서 잘 보여요.</div>,
  },
  reject_k: { title: "튀는 값 깎는 기준", pic: anim(rejectCh) },
  local_reach: { title: "찾는 거리", pic: anim(reachCh), text: <div>보통은 자동으로 둬요. 빨리 움직이는 구름이나 카메라가 두 겹으로 남으면 키워요.</div> },
  local_still: { title: "가만히 두는 정도", pic: anim(stillCh), text: <div>빈 하늘이 일렁이면 키우고, 느리게 움직이는 구름이 두 겹으로 남으면 줄여요.</div> },

  // ---- 깜빡임 ----
  flicker: { title: "화면 전체 깜빡임 잡기", pic: anim(flkWholeCh, FRAME), text: <div>타임랩스는 보통 켜 둬요.</div> },
  flicker_local: { title: "부분 깜빡임 잡기", pic: anim(flkPartCh, FRAME), text: <div>구름이나 안개 때문에 곳곳이 따로 깜빡일 때 켜요.</div> },
  flicker_window: { title: "평균 낼 앞뒤 장 수", pic: anim(flkWindowCh) },
  flicker_cells: { title: "부분 깜빡임 칸 수", pic: anim(flkCellsCh, FRAME) },
  real_change: { title: "진짜 변화로 볼 기준", pic: anim(realChangeCh), text: <div>값보다 크게 바뀐 칸은 안 고쳐요.</div> },
  flicker_limit: { title: "튄 한 장 막기", pic: anim(flkLimitCh), text: <div>차 불빛처럼 한 장만 튀는 장면에서 켜요.</div> },
  flicker_again: {
    title: "깜빡임 한 번 더 잡기",
    pic: anim(flkAgainCh),
    text: <div>완성본을 만들 때만 해서 미리보기에는 안 보여요. 완성본 시간이 약 1.6배 걸려요.</div>,
  },

  // ---- 별·잡티 ----
  star_boost: {
    title: "별 밝게",
    pic: (
      <Shots
        items={[
          ["끔", "sb_1"],
          ["1.5배", "sb_15"],
          ["3배", "sb_3"],
        ]}
        note="별만 골라 밝게 해요. 바탕 하늘은 거의 그대로예요."
      />
    ),
    text: <div>바탕 노이즈도 조금 늘어요.</div>,
  },
  dust: {
    title: "잡티 지우기",
    pic: (
      <Shots
        items={[
          ["끔", "dust_off"],
          ["켬", "dust_on"],
        ]}
        note="동그라미 안의 비행기 줄이 사라져요. 별똥별과 먼지도 지워요."
      />
    ),
  },
  dust_mode: { title: "잡티 찾기 방식", pic: anim(dustModeCh, FRAME) },
  dark_fill: {
    title: "어두운 점 메우기",
    pic: (
      <Shots
        items={[
          ["끔", "df_off"],
          ["세게", "df_on"],
        ]}
        note="동그라미 안에서 별 옆의 까만 점을 메워요. 사진은 6배 확대했어요."
      />
    ),
    text: <div>시간이 약 1.5배 걸려요.</div>,
  },

  // ---- 한 장 다듬기·결 ----
  luma_amount: {
    title: "다듬기 세기",
    pic: (
      <Shots
        items={[
          ["0", "l_0"],
          ["1 (영상 자동)", "l_1"],
          ["3", "l_3"],
        ]}
        note="세게 할수록 노이즈가 더 지워지지만 나뭇잎 결도 같이 뭉개져요."
      />
    ),
    text: <div>자동으로 두면 영상은 1.0, RAW는 0.5로 해요.</div>,
  },
  spatial: {
    title: "한 장 다듬기 켜기",
    pic: (
      <Shots
        items={[
          ["끔 (겹치기만)", "sp_off"],
          ["켬 (기본)", "sp_on"],
        ]}
        note="겹친 뒤 남은 노이즈를 한 번 더 지워요."
      />
    ),
  },
  chroma_amount: {
    title: "색 다듬기 세기",
    pic: (
      <Shots
        items={[
          ["0", "c_0"],
          ["1 (기본)", "c_1"],
          ["3", "c_3"],
        ]}
        note="색 얼룩만 지워요. 차이가 보이게 사진의 색을 2.5배 진하게 했어요."
      />
    ),
  },
  amount: {
    title: "원본과 섞기",
    pic: (
      <Shots
        items={[
          ["0%", "a_0"],
          ["50%", "a_50"],
          ["100% (기본)", "a_100"],
        ]}
        note="다듬기 전 사진과 얼마나 섞을지 정해요."
      />
    ),
  },
  edges: {
    title: "선·결 지키기",
    pic: (
      <Shots
        items={[
          ["0 (기본)", "e_0"],
          ["1", "e_1"],
        ]}
        note="나뭇잎 결이 덜 뭉개져요. 대신 노이즈도 조금 남아요."
      />
    ),
  },
  sharpen: {
    title: "또렷하게",
    pic: (
      <Shots
        items={[
          ["0 (기본)", "s_0"],
          ["1", "s_1"],
        ]}
        note="다듬은 뒤 윤곽을 또렷하게 해요. 세게 하면 얼룩 테두리도 진해져요."
      />
    ),
  },
  grain: {
    title: "질감 남기기",
    pic: (
      <Shots
        items={[
          ["0 (기본)", "g_0"],
          ["1", "g_1"],
        ]}
        note="아주 고운 결을 남겨요. 값을 크게 하면 노이즈도 그만큼 남아요."
      />
    ),
  },
  by_size: {
    title: "크기별 세기",
    pic: (
      <Shots
        items={[
          ["고운 것만 세게", "bs_1"],
          ["중간만 세게", "bs_2"],
          ["굵은 것만 세게", "bs_3"],
        ]}
        note="노이즈 크기마다 지우는 세기를 따로 정해요."
      />
    ),
  },
};

// 미리보기 도구(손잡이가 아닌 곳)
export const TOOL_HELP: Record<string, Help> = {
  view: { title: "보는 법", pic: anim(viewCh) },
  hdr: {
    title: "HDR로 보기",
    pic: (
      <Shots
        items={[
          ["일반 밝기", "hdr_off"],
          ["HDR", "hdr_on"],
        ]}
        note="HDR은 밝은 불빛도 하얗게 날아가지 않아요. 이 그림은 HDR 모습을 일반 화면에 흉내 낸 거예요."
      />
    ),
    text: <div>HDR 영상을 HDR 화면에서 볼 때만 켜져요. 켜든 끄든 저장은 HDR 그대로 해요.</div>,
  },
  full: {
    title: "원래 크기로 보기",
    pic: (
      <Shots
        items={[
          ["줄여서 계산", "res_off"],
          ["원래 크기", "res_on"],
        ]}
        note="끄면 빠르지만 조금 흐려요. 켜면 원래 크기로 정확하게 계산해요."
      />
    ),
    text: <div>완성본은 늘 원래 크기예요.</div>,
  },
  timeline: { title: "장면 줄", pic: anim(timelineCh) },
};
