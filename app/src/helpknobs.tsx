// 3 섞기·미리보기 ⓘ 카드 표(사진으로 되면 사진, 설명이 어려우면 애니메이션).
// 사진 = 진짜 렌더(lab/make_help_pics.py), 대본 = helpmix.ts·helptools.ts. 사진 글은 한 줄, 맨 아래 글은 언제 쓰는지만.
import type { ReactNode } from "react";
import { Shots, Story } from "./helppics";
import type { Chapter } from "./helpstories";
import { flkAgainCh, flkCellsCh, flkLimitCh, flkPartCh, flkWholeCh, flkWindowCh, ghostCh, rangeCh, realChangeCh, rejectCh, stackCh } from "./helpmix";
import { dustModeCh, timelineCh, viewCh } from "./helptools";
import { reachCh, stillCh } from "./helpalign";
import { KO, t } from "./i18n";

export type Help = { title: string; pic: ReactNode; text?: ReactNode };
const anim = (chapters: Chapter[], h = 340) => <Story chapters={chapters} h={h} />;
const FRAME = 405;

export const KNOB_HELP: Record<string, Help> = {
  // ---- 섞기 ----
  stack: {
    title: t("섞기 방식", "Blend mode"),
    pic: anim(stackCh),
    text: (
      <div>
        {KO ? (
          <>
            보통은 <b>섬세하게</b>를 써요. 움직이는 불빛이 없고 빨리 끝내고 싶으면 <b>평균</b>을 써요.
          </>
        ) : (
          <>
            Usually use <b>Fine</b>. If there are no moving lights and you want it done fast, use <b>Average</b>.
          </>
        )}
      </div>
    ),
  },
  window: {
    title: t("겹칠 장 수", "Frames to stack"),
    pic: (
      <Shots
        items={[
          [t("3장", "3 frames"), "win_3"],
          [t("7장 (기본)", "7 frames (default)"), "win_7"],
          [t("15장", "15 frames"), "win_15"],
        ]}
        note={t("겹치는 장이 많을수록 노이즈가 줄어요.", "The more frames you stack, the less noise.")}
      />
    ),
    text: <div>{t("15장씩 겹치면 7장씩보다 시간이 약 1.9배 걸려요.", "Stacking 15 frames takes about 1.9x as long as 7.")}</div>,
  },
  strength: {
    title: t("'같다'고 볼 범위", "'Same' range"),
    pic: anim(rangeCh),
    text: (
      <div>
        {t(
          "기본값은 2.0이에요. 그림 속 사진은 0.5(좁게)와 6(넓게)으로 실제로 만든 결과예요.",
          "The default is 2.0. The photos in the pictures are real results made at 0.5 (narrow) and 6 (wide).",
        )}
      </div>
    ),
  },
  chroma_window: {
    title: t("색만 더 많은 장 섞기", "Blend more frames for color"),
    pic: (
      <Shots
        items={[
          [t("끔", "Off"), "chroma_off"],
          [t("15장", "15 frames"), "chroma_on"],
        ]}
        note={t(
          "보라색과 누런색 얼룩이 줄어요. 차이가 보이게 사진의 색을 2.5배 진하게 했어요.",
          "Purple and yellowish blotches are reduced. Colors in the photos are boosted 2.5x so you can see the difference.",
        )}
      />
    ),
    text: <div>{t("시간은 약 1.5배 걸려요.", "Takes about 1.5x as long.")}</div>,
  },
  ghost_cut: {
    title: t("불빛 잔상 끊기", "Cut light ghosting"),
    pic: anim(ghostCh),
    text: <div>{t("값이 작을수록 더 많이 끊어요. 기본은 꺼 둬요.", "Lower values cut more. Off by default.")}</div>,
  },
  light_match: {
    title: t("구름 경계 자글자글 줄이기", "Reduce grain at cloud edges"),
    pic: (
      <>
        <Shots items={[[t("구름 가장자리", "Cloud edges"), "cloud_where"]]} ratio="1102 / 250" />
        <Shots
          items={[
            [t("끔", "Off"), "cloud_off"],
            [t("켬", "On"), "cloud_on"],
          ]}
          note={t(
            "구름은 장마다 밝기가 조금씩 달라요. 끄면 섞이는 곳과 안 섞이는 곳이 갈려 자글자글해요. 켜면 밝기를 먼저 맞춰서 고르게 섞여요.",
            "Clouds change brightness a little from frame to frame. When off, some spots get blended and some don't, so it looks grainy. When on, brightness is matched first, so it blends evenly.",
          )}
        />
      </>
    ),
    text: (
      <div>
        {t(
          "사진은 아래 '덜 지워진 곳 더 다듬기'를 끄고 만들었어요. 기본 상태처럼 그것까지 켜면 이 손잡이를 끈 쪽이 조금 더 매끈해요. 켠 쪽은 희미한 별이 더 남아요. 켜면 흐르는 구름 잔상이 조금 늘어요. 기본은 꺼 둬요.",
          "These photos were made with 'Smooth leftover noise' below turned off. With that on as well, as by default, turning this setting off looks a little smoother. Turning it on keeps more faint stars. When on, ghosting from drifting clouds goes up a little. Off by default.",
        )}
      </div>
    ),
  },
  even_denoise: {
    title: t("덜 지워진 곳 더 다듬기", "Smooth leftover noise"),
    pic: (
      <>
        <Shots items={[[t("물에 비친 불빛", "Lights reflected on water"), "ed_where"]]} ratio="1102 / 250" />
        <Shots
          items={[
            [t("끔", "Off"), "ed_off"],
            [t("켬 (기본)", "On (default)"), "ed_on"],
          ]}
          note={t(
            "겹친 뒤에도 노이즈가 많이 남은 곳이 있어요. 그런 곳만 골라 더 지워요.",
            "Some spots still have a lot of noise after stacking. It picks just those spots and removes more.",
          )}
        />
      </>
    ),
    text: (
      <div>
        {t(
          "값은 더 지우는 세기의 최대 배수예요. 차이는 물과 구름 가장자리에서 잘 보여요.",
          "The value is the most it can multiply the extra removal. The difference shows best on water and cloud edges.",
        )}
      </div>
    ),
  },
  reject_k: { title: t("튀는 값 깎는 기준", "Outlier clipping threshold"), pic: anim(rejectCh) },
  local_reach: {
    title: t("찾는 거리", "Search distance"),
    pic: anim(reachCh),
    text: (
      <div>
        {t(
          "보통은 자동으로 둬요. 빨리 움직이는 구름이나 카메라가 두 겹으로 남으면 키워요.",
          "Usually leave it on Auto. Raise it if fast clouds or camera movement stay doubled.",
        )}
      </div>
    ),
  },
  local_still: {
    title: t("가만히 두는 정도", "Stillness"),
    pic: anim(stillCh),
    text: (
      <div>
        {t(
          "빈 하늘이 일렁이면 키우고, 느리게 움직이는 구름이 두 겹으로 남으면 줄여요.",
          "Raise it if empty sky wobbles. Lower it if slow clouds stay doubled.",
        )}
      </div>
    ),
  },

  // ---- 깜빡임 ----
  flicker: {
    title: t("화면 전체 깜빡임 잡기", "Remove global flicker"),
    pic: anim(flkWholeCh, FRAME),
    text: <div>{t("타임랩스는 보통 켜 둬요.", "For timelapses, usually leave it on.")}</div>,
  },
  flicker_local: {
    title: t("부분 깜빡임 잡기", "Remove local flicker"),
    pic: anim(flkPartCh, FRAME),
    text: <div>{t("구름이나 안개 때문에 곳곳이 따로 깜빡일 때 켜요.", "Turn it on when clouds or fog make different areas flicker on their own.")}</div>,
  },
  flicker_window: { title: t("평균 낼 앞뒤 장 수", "Frames to average"), pic: anim(flkWindowCh) },
  flicker_cells: { title: t("부분 깜빡임 칸 수", "Local flicker cells"), pic: anim(flkCellsCh, FRAME) },
  real_change: {
    title: t("진짜 변화로 볼 기준", "Real change threshold"),
    pic: anim(realChangeCh),
    text: <div>{t("값보다 크게 바뀐 칸은 안 고쳐요.", "Cells that change more than this value are left alone.")}</div>,
  },
  flicker_limit: {
    title: t("튄 한 장 막기", "Block single-frame jumps"),
    pic: anim(flkLimitCh),
    text: <div>{t("차 불빛처럼 한 장만 튀는 장면에서 켜요.", "Turn it on for scenes where a single frame jumps, like with car lights.")}</div>,
  },
  flicker_again: {
    title: t("깜빡임 한 번 더 잡기", "Second flicker pass"),
    pic: anim(flkAgainCh),
    text: (
      <div>
        {t(
          "완성본을 만들 때만 해서 미리보기에는 안 보여요. 완성본 시간이 약 1.6배 걸려요.",
          "It runs only when making the final output, so you won't see it in the preview. The final output takes about 1.6x as long.",
        )}
      </div>
    ),
  },

  // ---- 별·잡티 ----
  star_boost: {
    title: t("별 밝게", "Brighten stars"),
    pic: (
      <Shots
        items={[
          [t("끔", "Off"), "sb_1"],
          [t("1.5배", "1.5x"), "sb_15"],
          [t("3배", "3x"), "sb_3"],
        ]}
        note={t("별만 골라 밝게 해요. 바탕 하늘은 거의 그대로예요.", "Brightens only the stars. The sky behind them stays almost the same.")}
      />
    ),
    text: <div>{t("바탕 노이즈도 조금 늘어요.", "Background noise goes up a little too.")}</div>,
  },
  dust: {
    title: t("잡티 지우기", "Remove specks"),
    pic: (
      <Shots
        items={[
          [t("끔", "Off"), "dust_off"],
          [t("켬", "On"), "dust_on"],
        ]}
        note={t(
          "동그라미 안의 비행기 줄이 사라져요. 별똥별과 먼지도 지워요.",
          "The plane trail inside the circle disappears. It also removes meteors and dust.",
        )}
      />
    ),
  },
  dust_mode: { title: t("잡티 찾기 방식", "Speck detection"), pic: anim(dustModeCh, FRAME) },
  dark_fill: {
    title: t("어두운 점 메우기", "Fill dark spots"),
    pic: (
      <Shots
        items={[
          [t("끔", "Off"), "df_off"],
          [t("세게", "Strong"), "df_on"],
        ]}
        note={t(
          "동그라미 안에서 별 옆의 까만 점을 메워요. 사진은 6배 확대했어요.",
          "Fills the black dots next to stars inside the circle. The photos are zoomed in 6x.",
        )}
      />
    ),
    text: <div>{t("시간이 약 1.5배 걸려요.", "Takes about 1.5x as long.")}</div>,
  },

  // ---- 한 장 다듬기·결 ----
  luma_amount: {
    title: t("다듬기 세기", "Smoothing strength"),
    pic: (
      <Shots
        items={[
          ["0", "l_0"],
          [t("1 (영상 자동)", "1 (auto for video)"), "l_1"],
          ["3", "l_3"],
        ]}
        note={t("세게 할수록 노이즈가 더 지워지지만 나뭇잎 결도 같이 뭉개져요.", "Stronger settings remove more noise, but leaf texture gets smeared too.")}
      />
    ),
    text: <div>{t("자동으로 두면 영상은 1.0, RAW는 0.5로 해요.", "On auto, video uses 1.0 and RAW uses 0.5.")}</div>,
  },
  spatial: {
    title: t("한 장 다듬기 켜기", "Single-frame smoothing"),
    pic: (
      <Shots
        items={[
          [t("끔 (겹치기만)", "Off (stacking only)"), "sp_off"],
          [t("켬 (기본)", "On (default)"), "sp_on"],
        ]}
        note={t("겹친 뒤 남은 노이즈를 한 번 더 지워요.", "Removes the noise left after stacking one more time.")}
      />
    ),
  },
  chroma_amount: {
    title: t("색 다듬기 세기", "Color smoothing strength"),
    pic: (
      <Shots
        items={[
          ["0", "c_0"],
          [t("1 (기본)", "1 (default)"), "c_1"],
          ["3", "c_3"],
        ]}
        note={t(
          "색 얼룩만 지워요. 차이가 보이게 사진의 색을 2.5배 진하게 했어요.",
          "Removes only color blotches. Colors in the photos are boosted 2.5x so you can see the difference.",
        )}
      />
    ),
  },
  amount: {
    title: t("원본과 섞기", "Mix with original"),
    pic: (
      <Shots
        items={[
          ["0%", "a_0"],
          ["50%", "a_50"],
          [t("100% (기본)", "100% (default)"), "a_100"],
        ]}
        note={t("다듬기 전 사진과 얼마나 섞을지 정해요.", "Sets how much of the photo before smoothing to mix back in.")}
      />
    ),
  },
  edges: {
    title: t("선·결 지키기", "Keep lines and texture"),
    pic: (
      <Shots
        items={[
          [t("0 (기본)", "0 (default)"), "e_0"],
          ["1", "e_1"],
        ]}
        note={t("나뭇잎 결이 덜 뭉개져요. 대신 노이즈도 조금 남아요.", "Leaf texture smears less. But a little noise remains too.")}
      />
    ),
  },
  sharpen: {
    title: t("또렷하게", "Sharpen"),
    pic: (
      <Shots
        items={[
          [t("0 (기본)", "0 (default)"), "s_0"],
          ["1", "s_1"],
        ]}
        note={t(
          "다듬은 뒤 윤곽을 또렷하게 해요. 세게 하면 얼룩 테두리도 진해져요.",
          "Sharpens outlines after smoothing. Set high, the edges of blotches get stronger too.",
        )}
      />
    ),
  },
  grain: {
    title: t("질감 남기기", "Keep grain"),
    pic: (
      <Shots
        items={[
          [t("0 (기본)", "0 (default)"), "g_0"],
          ["1", "g_1"],
        ]}
        note={t("아주 고운 결을 남겨요. 값을 크게 하면 노이즈도 그만큼 남아요.", "Keeps very fine texture. Higher values leave that much more noise too.")}
      />
    ),
  },
  by_size: {
    title: t("크기별 세기", "Strength by size"),
    pic: (
      <Shots
        items={[
          [t("고운 것만 세게", "Strong on fine"), "bs_1"],
          [t("중간만 세게", "Strong on medium"), "bs_2"],
          [t("굵은 것만 세게", "Strong on coarse"), "bs_3"],
        ]}
        note={t("노이즈 크기마다 지우는 세기를 따로 정해요.", "Sets how strongly to remove each size of noise.")}
      />
    ),
  },
};

// 미리보기 도구(손잡이가 아닌 곳)
export const TOOL_HELP: Record<string, Help> = {
  view: { title: t("보는 법", "View modes"), pic: anim(viewCh) },
  hdr: {
    title: t("HDR로 보기", "View in HDR"),
    pic: (
      <Shots
        items={[
          [t("일반 밝기", "SDR"), "hdr_off"],
          ["HDR", "hdr_on"],
        ]}
        note={t(
          "HDR은 밝은 불빛도 하얗게 날아가지 않아요. 이 그림은 HDR 모습을 일반 화면에 흉내 낸 거예요.",
          "In HDR, bright lights don't blow out to white. This picture imitates the HDR look on a normal screen.",
        )}
      />
    ),
    text: (
      <div>
        {t(
          "HDR 영상을 HDR 화면에서 볼 때만 켜져요. 켜든 끄든 저장은 HDR 그대로 해요.",
          "It only turns on when you view HDR video on an HDR screen. On or off, it saves in HDR either way.",
        )}
      </div>
    ),
  },
  full: {
    title: t("원래 크기로 보기", "View at full size"),
    pic: (
      <Shots
        items={[
          [t("줄여서 계산", "Computed smaller"), "res_off"],
          [t("원래 크기", "Full size"), "res_on"],
        ]}
        note={t("끄면 빠르지만 조금 흐려요. 켜면 원래 크기로 정확하게 계산해요.", "Off is faster but a little blurry. On computes accurately at full size.")}
      />
    ),
    text: <div>{t("완성본은 늘 원래 크기예요.", "The final output is always full size.")}</div>,
  },
  timeline: { title: t("장면 줄", "Timeline"), pic: anim(timelineCh) },
};
