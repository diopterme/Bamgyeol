/* C 로 부르는 엔진 입구(Rust·다른 언어용). 파일은 안 엶 — 읽기·쓰기(ffmpeg)는 부르는 쪽 몫.
   규칙: int 를 돌려주는 함수는 0 = 성공, 음수 = 실패(VN_ERR_*, vn_last_error() 에 한국어 문장, 같은 스레드에서 읽을
   것). 핸들을 돌려주는 함수는 실패하면 NULL(까닭은 같은 스레드의 vn_last_error·vn_last_error_code). 핸들은 *_free 로
   돌려줌. 돌려준 포인터의 수명은 함수마다 적음(안 적었으면 핸들을 놓을 때까지). 평면은 행 우선 float, 영상 코드값은 (3,
   H, W) uint16(Y 전부, Cb 전부, Cr 전부). code_scale = (Y 검은점, Y 폭, C 가운데, C 폭): 실수 = (코드 − 검은점·가운데)
   / 폭 (lab/media_in.code_scale). */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vn_settings vn_settings;
typedef struct vn_image vn_image;
typedef struct vn_renderer vn_renderer;
typedef struct vn_output vn_output;
typedef struct vn_preview vn_preview;

#define VN_ABI_VERSION 1  /* 함수 모양이나 뜻이 바뀌면 올림 */
int vn_abi_version(void); /* 이 라이브러리를 만든 VN_ABI_VERSION */

#define VN_ERR_FAILED (-1)  /* 실패 */
#define VN_ERR_GPU_OOM (-2) /* GPU 메모리를 못 잡음 — 띠로 나누거나 CPU 로 다시 하면 될 수 있음 */
/* 이 스레드의 마지막 실패 문장·번호(VN_ERR_*). 문장은 이 스레드에서 다음 실패가 날 때까지 유효 */
const char* vn_last_error(void);
int vn_last_error_code(void);

/* 계산 스레드·GPU */
void vn_set_threads(int n);
void vn_set_serial_here(int on); /* 이 스레드의 계산은 일꾼 없이(저장 스레드가 본 계산 일꾼을 안 빼앗게) */
int vn_gpu_available(void);
void vn_set_gpu(int on);
int vn_gpu_encode_supported(void);
/* 따로 달린 GPU 메모리(GB). 메모리를 CPU 와 나눠 쓰거나(맥) GPU 가 없으면 0 */
double vn_gpu_memory_gb(void);
double vn_total_memory_gb(void);

/* 설정: 기본값(lab/jobs.py DEFAULTS)으로 시작, 이름·글자 값으로 바꿈. 참·거짓 "true"/"false", by_size "1,1,1". */
vn_settings* vn_settings_new(void);
void vn_settings_free(vn_settings* s);
int vn_settings_set(vn_settings* s, const char* key, const char* value);
int vn_settings_validate(const vn_settings* s);
/* 값을 글자로(buf 크기 len). 돌려줌: 글자 길이, 모르는 이름이면 -1. */
int vn_settings_get(const vn_settings* s, const char* key, char* buf, size_t len);
int vn_reach(const vn_settings* s); /* 겹치기 앞쪽(지나간) 장 수, s = NULL 이면 0 */
int vn_ahead(const vn_settings* s); /* 겹치기 뒤쪽(앞으로 올) 장 수 — 잔상은 0, s = NULL 이면 0 */
/* 화면용 설정 표 JSON(이름·형·기본·범위·선택지·홀수 규칙). 늘 같은 글자, 놓지 말 것. */
const char* vn_settings_schema(void);

/* 장 한 장(Y·Cb·Cr 실수) */
vn_image* vn_image_from_codes(const uint16_t* codes, int h, int w, const double code_scale[4]);
void vn_image_free(vn_image* im);

/* 분석(render_video.analyze) */
int vn_luma_small(const vn_image* im, const char* transfer, const char* matrix, float* out); /* 선형 밝기 h*w */
int vn_flicker_grid(int h, int w, const vn_settings* s, int* gy, int* gx);                   /* 부분 깜빡임 칸 수 */
/* lumas = t 장 × h*w. g_out[t] = 화면 전체 깜빡임 곱, cells_out[t*gy*gx] = 칸 곱(끄면 1). */
int vn_flicker_analysis(const float* lumas, int t, int h, int w, const vn_settings* s, double* g_out,
                        double* cells_out);
/* 하늘 지도: frames[n] 중 mid·mid±7 만 씀(나머지는 NULL 이어도 됨). out = h*w */
int vn_find_sky(const vn_image* const* frames, int n, int mid, float* out);
/* ref 와 gap 장 떨어진 img 사이에 땅 통째 밀림이 보이나(카메라 움직임) → *moved 0/1 */
int vn_ground_moves(const vn_image* ref, const vn_image* img, int gap, int* moved);
/* 하늘 움직임: ref 의 점 xy[n*2](x, y) 가 gap 장 떨어진 img 에서 어디인지 → out[n*2]. 별이 모자라 못 찾으면 *found =
 * 0(점 그대로) */
int vn_sky_map_points(const vn_image* ref, const vn_image* img, int gap, const double* xy, int n, double* out,
                      int* found);
/* 하늘·땅 나누기(skymap.h): ref 와 gap 장 떨어진 img 만으로 → out[h*w] 0~1 하늘 지도 */
int vn_sky_split(const vn_image* ref, const vn_image* img, int gap, float* out);

/* 창 처리기(render_video.chunk 안쪽). cells = t*cells_c (NULL = 부분 깜빡임 없음), sky = NULL 이면 하늘 맞추기 안 함,
   sky_key = -1 아니면 카메라 움직임(지도는 그 장 것), strip_rows = -1 자동 / 0 통째, hold_aligned = 1 이면 띠일 때 맞춘
   이웃을 통째로 들고 씀(빠름, 메모리 더), gpu_lean = 1 이면 GPU 메모리 아껴 쓰기, compact_scale = NULL 아니면 16비트
   보관. */
vn_renderer* vn_renderer_new(const vn_settings* s, const char* transfer, const char* matrix, int start, const double* g,
                             int t, const double* cells, int cells_c, const float* sky, int sky_h, int sky_w,
                             int sky_key, int strip_rows, int hold_aligned, int gpu_lean, const double* compact_scale);
void vn_renderer_free(vn_renderer* r);
/* 하늘 움직임 한 번 재서 고정(설정 sky_hold): v = vn_measure_sky 가 쓴 VN_SKY_MOTION_LEN 개 숫자. 장을 넣기 전에 부름
 */
#define VN_SKY_MOTION_LEN 32
int vn_renderer_hold_sky(vn_renderer* r, const double* v);
/* frames[mid] 기준 다른 장(같은 크기, 원본 차례 그대로)으로 하늘 움직임을 렌더처럼 재서 out[VN_SKY_MOTION_LEN] 에.
   sky = 원래 크기 하늘 지도, steady = 제자리 물체(h*w, 0/1 — NULL 이면 장이 7장일 때 그 장들로 찾음, 아니면 없이).
   별이 모자라거나 카메라가 움직여 못 재면 *found = 0 */
int vn_measure_sky(const vn_image* const* frames, int n, int mid, const float* sky, const uint8_t* steady, double* out,
                   int* found);
/* 제자리 물체(cpp/src/steady.h): 안 옮긴 7장(같은 크기, 차례대로) → out[h*w] 0/1, *any = 하나라도 있나 */
int vn_steady_objects(const vn_image* const* frames, int n, uint8_t* out, int* any);
/* 제자리 물체(vn_steady_objects 값, h*w = 하늘 지도 크기): 가만있는 카메라 하늘 맞추기면 하늘 지도에서 뺌.
   장을 넣기 전에, 한 번만 */
int vn_renderer_steady(vn_renderer* r, const uint8_t* m, int h, int w);
/* 미리보기 제자리 물체(넣는 장 크기 h*w, NULL = 없음) — 렌더(vn_renderer_steady)와 같은 값이면 같은 결과 */
int vn_preview_steady(vn_preview* p, const uint8_t* m, int h, int w);
/* 영상 코드값 장 k 를 넣고 원본 미리보기(SDR 8비트, (h/down)*(w/down)*3)를 preview 에 씀 */
int vn_renderer_add_codes(vn_renderer* r, int k, const uint16_t* codes, int h, int w, const double code_scale[4],
                          const char* matrix, int down, uint8_t* preview);
typedef struct {
  int bits;
  double dither;
  uint64_t seed;
  const char* matrix;
  int down;
} vn_outspec;
/* t 를 맡기고 끝난 장을 *done 에(없으면 NULL). out 을 주면 결과 대신 저장 코드값·미리보기. */
int vn_renderer_submit(vn_renderer* r, int t, int lo, int hi, const vn_outspec* out, vn_output** done);
int vn_renderer_flush(vn_renderer* r, vn_output** done);

int vn_output_frame(const vn_output* o); /* 결과의 장 번호, o = NULL 이면 -1 */
/* 결과 → 저장 코드값 + 미리보기(평면은 놓음) */
int vn_output_encode(vn_output* o, int bits, double dither, uint64_t seed, const char* matrix, int down);
/* 저장 코드값·미리보기: 코드값으로 만든 결과(encode 뒤 또는 out 을 준 submit)만, 아니면 NULL. vn_output_free 까지 유효
 */
const uint16_t* vn_output_codes(const vn_output* o, int* h, int* w);
const uint8_t* vn_output_preview(const vn_output* o, int* ph, int* pw);
void vn_output_free(vn_output* o);

/* 미리보기 세션(화면 조정 탭, cpp/src/preview.h): 깜빡임 곱·하늘 지도는 창 처리기와 같게(카메라가 움직일 때만 sky_key =
   보는 장, sky = 조각 첫 장 지도, drift = 그 장까지 땅 밀림 합). 앞뒤 장은 원본 그대로 넣음(엔진이 복사).
   겹친 장은 설정 두 벌까지 기억 → 다듬기 손잡이만 바뀌면 영역만 다시. */
vn_preview* vn_preview_new(const char* transfer, const char* matrix, int start, const double* g, int t,
                           const double* cells, int cells_c, const float* sky, int sky_h, int sky_w, int sky_key);
void vn_preview_free(vn_preview* p);
int vn_preview_hold_sky(vn_preview* p, const double* v); /* v = NULL 이면 잰 하늘 움직임 없앰 */
int vn_preview_add(vn_preview* p, int k, vn_image* im);  /* im 안의 장을 엔진이 가져감(핸들은 그대로 free) */
int vn_preview_keep(vn_preview* p, int lo, int hi);      /* [lo, hi) 밖 장은 놓음 */
/* 깜빡임 곱·하늘 지도만 바꿈(A·B 깜빡임 손잡이가 다르거나 카메라가 움직여 보는 장이 바뀜). 넣어 둔 장·기억한 결과는
 * 그대로. */
int vn_preview_analysis(vn_preview* p, const double* g, int t, const double* cells, int cells_c, const float* sky,
                        int sky_h, int sky_w, int sky_key, double drift_x, double drift_y);
/* 장 t(앞뒤 장 [lo, hi) — 렌더처럼 원본 끝에서 잘림)를 설정 s 로, 영역 (x, y, w, h) 을 1/down 으로.
   original = 1 이면 결과 대신 원본(s 무시). sdr 이 있으면 SDR 8비트 RGB(미리보기 영상과 같은 식),
   linear 가 있으면 선형 RGB(BT.2020, 1 = 보통 흰색 203nit, HDR 화면용). 크기 (h/down)*(w/down)*3 → *out_h, *out_w. */
int vn_preview_region(vn_preview* p, const vn_settings* s, int t, int lo, int hi, int x, int y, int w, int h, int down,
                      int original, uint8_t* sdr, float* linear, int* out_h, int* out_w);

/* 노이즈 기록(Y·Cb·Cr 3장): 평평한 수 배열로 주고받음 — 채널마다 [밝기 경계 nbins+1][σ 대역 nb × 구간 nbins].
   크기는 vn_profile_size. 손으로 잰 값은 영상 전체에 고정(자동은 8장마다 다시 잼). */
void vn_profile_size(int* nb, int* nbins);
/* t 의 겹친 장에서 자동으로 잰 기록 → auto_out, boxes(x,y,w,h × n, 64×64 이상)가 있으면 그 네모로 크기를 맞춘 기록 →
 * box_out */
int vn_preview_profiles(vn_preview* p, const vn_settings* s, int t, int lo, int hi, const int* boxes, int n,
                        double* auto_out, double* box_out);
int vn_preview_fix_profiles(vn_preview* p, const double* data); /* NULL = 자동으로 */
/* 자동 기록이 재는 곳: t 의 겹친 장 밝기 8×8 칸마다 1 = 잼 → out(칸 h*w, cap 이상이어야). out 이 NULL 이면 *h, *w 만.
 */
int vn_preview_noise_spots(vn_preview* p, const vn_settings* s, int t, int lo, int hi, uint8_t* out, int cap, int* h,
                           int* w);
int vn_renderer_fix_profiles(vn_renderer* r, const double* data); /* 장을 넣기 전에 */

/* 사진 묶음 */
/* 인터리브 R'G'B' (h*w*3) → 장. small > 0 이면 폭이 small 언저리가 되게 칸 평균으로 줄임(분석용, loaders.downscale). */
vn_image* vn_image_from_rgb(const float* rgb, int h, int w, int small, const char* matrix);
int vn_image_dims(const vn_image* im, int* h, int* w);
/* f×f 칸 평균으로 줄인 새 장(남는 줄·칸은 버림) — 큰 원본을 빠른 미리보기 크기로 */
vn_image* vn_image_down(const vn_image* im, int f);
int vn_image_preview(const vn_image* im, const char* matrix, int down, uint8_t* out); /* (h/down)*(w/down)*3 */
int vn_renderer_add(vn_renderer* r, int k, vn_image* im); /* im 안의 장을 엔진이 가져감(핸들은 그대로 free) */
/* 카메라 움직임: u−1 장 땅 점이 u 장 기준 어디로(렌더 하늘 지도 한 걸음, 두 장 다 넣은 뒤). 땅이 보이면 *found = 1 */
int vn_renderer_ground_step(vn_renderer* r, int u, int* found, double* dx, double* dy);
int vn_renderer_keep(vn_renderer* r, int lo, int hi); /* [lo, hi) 밖 장은 버림 */
int vn_output_dims(const vn_output* o, int* h, int* w);
int vn_output_rgb(const vn_output* o, const char* matrix, float* out); /* 결과 → 인터리브 R'G'B' */
int vn_output_sdr(const vn_output* o, const char* matrix, int down, uint8_t* out);
/* 사진 저장용 정수(media_out.to_ints)의 한 토막: rgb·out 은 장의 off 번째 값부터 n 개(나눠 여러 스레드로 불러도 통째와
   같은 값), dither 0 이면 파이썬과 같은 값 */
int vn_quantize_rgb_at(const float* rgb, size_t n, int bits, double dither, uint64_t seed, size_t off, uint16_t* out);
/* 사진 저장: 원본 색·밝기 방식 → 저장 설정(media_out.match_source / colorio.convert, HDR→SDR 이면 톤매핑). 제자리에서
 * 바꿈. */
int vn_convert_rgb(float* rgb, size_t pixels, const char* src_transfer, const char* src_primaries,
                   const char* dst_transfer, const char* dst_primaries, double peak_nits);
/* RAW: 고장 점 고친 뒤 현상(선형 Rec.2020) → 흰색 1000nit PQ → 장(bt2020). small > 0 이면 반 크기 현상 + 줄임(분석용).
 */
int vn_has_raw(void);
int vn_raw_size(const char* path, int* h, int* w);
vn_image* vn_raw_image(const char* path, int small);

/* JXL 저장(libjxl, cjxl 과 같은 값). rgb = 인터리브 R'G'B' 실수(h*w*3), peak <= 0 이면 최대 밝기 안 적음.
   primaries bt2020/p3/bt709, transfer pq/hlg/sdr. 빌드에 libjxl 이 없으면 vn_jxl_available() = 0 */
int vn_jxl_available(void);
int vn_jxl_save(const char* path, const float* rgb, int h, int w, int bits, int effort, double distance, double peak,
                const char* primaries, const char* transfer);

#ifdef __cplusplus
}
#endif
