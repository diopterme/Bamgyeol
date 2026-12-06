// 생성됨: lab/gen_settings.py 가 lab/jobs.py DEFAULTS·CHOICES·RANGES 에서 만듦. 손으로 고치지 말 것.
#pragma once
#include <array>
#include <stdexcept>
#include <string>

#include "lang.h"

namespace vn {

using Triple = std::array<double, 3>;

enum class Align { Local, None, Sky };
inline const char* choiceName(Align v) {
  switch (v) {
    case Align::Local: return "local";
    case Align::None: return "none";
    case Align::Sky: return "sky";
  }
  return "";
}
inline void parseChoice(const std::string& t, Align& v) {
  if (t == "local") {
    v = Align::Local;
    return;
  }
  if (t == "none") {
    v = Align::None;
    return;
  }
  if (t == "sky") {
    v = Align::Sky;
    return;
  }
  throw std::invalid_argument(std::string(tr("align는 ['local', 'none', 'sky'] 중 하나여야 합니다: ", "align must be one of ['local', 'none', 'sky']: ")) + t);
}

enum class Stack { Echo, Mean, None, Reject, Similar };
inline const char* choiceName(Stack v) {
  switch (v) {
    case Stack::Echo: return "echo";
    case Stack::Mean: return "mean";
    case Stack::None: return "none";
    case Stack::Reject: return "reject";
    case Stack::Similar: return "similar";
  }
  return "";
}
inline void parseChoice(const std::string& t, Stack& v) {
  if (t == "echo") {
    v = Stack::Echo;
    return;
  }
  if (t == "mean") {
    v = Stack::Mean;
    return;
  }
  if (t == "none") {
    v = Stack::None;
    return;
  }
  if (t == "reject") {
    v = Stack::Reject;
    return;
  }
  if (t == "similar") {
    v = Stack::Similar;
    return;
  }
  throw std::invalid_argument(std::string(tr("stack는 ['echo', 'mean', 'none', 'reject', 'similar'] 중 하나여야 합니다: ", "stack must be one of ['echo', 'mean', 'none', 'reject', 'similar']: ")) + t);
}

enum class DustMode { Careful, Fast };
inline const char* choiceName(DustMode v) {
  switch (v) {
    case DustMode::Careful: return "careful";
    case DustMode::Fast: return "fast";
  }
  return "";
}
inline void parseChoice(const std::string& t, DustMode& v) {
  if (t == "careful") {
    v = DustMode::Careful;
    return;
  }
  if (t == "fast") {
    v = DustMode::Fast;
    return;
  }
  throw std::invalid_argument(std::string(tr("dust_mode는 ['careful', 'fast'] 중 하나여야 합니다: ", "dust_mode must be one of ['careful', 'fast']: ")) + t);
}

enum class Spatial { None, Patch, Pyramid };
inline const char* choiceName(Spatial v) {
  switch (v) {
    case Spatial::None: return "none";
    case Spatial::Patch: return "patch";
    case Spatial::Pyramid: return "pyramid";
  }
  return "";
}
inline void parseChoice(const std::string& t, Spatial& v) {
  if (t == "none") {
    v = Spatial::None;
    return;
  }
  if (t == "patch") {
    v = Spatial::Patch;
    return;
  }
  if (t == "pyramid") {
    v = Spatial::Pyramid;
    return;
  }
  throw std::invalid_argument(std::string(tr("spatial는 ['none', 'patch', 'pyramid'] 중 하나여야 합니다: ", "spatial must be one of ['none', 'patch', 'pyramid']: ")) + t);
}

enum class Device { Both, Cpu, Gpu };
inline const char* choiceName(Device v) {
  switch (v) {
    case Device::Both: return "both";
    case Device::Cpu: return "cpu";
    case Device::Gpu: return "gpu";
  }
  return "";
}
inline void parseChoice(const std::string& t, Device& v) {
  if (t == "both") {
    v = Device::Both;
    return;
  }
  if (t == "cpu") {
    v = Device::Cpu;
    return;
  }
  if (t == "gpu") {
    v = Device::Gpu;
    return;
  }
  throw std::invalid_argument(std::string(tr("device는 ['both', 'cpu', 'gpu'] 중 하나여야 합니다: ", "device must be one of ['both', 'cpu', 'gpu']: ")) + t);
}

// X(형, 이름, 기본값)
#define VN_SETTINGS_FIELDS(X) \
  X(int, window, 7) \
  X(int, chroma_window, 0) \
  X(Align, align, Align::Sky) \
  X(Stack, stack, Stack::Similar) \
  X(double, strength, 2.0) \
  X(bool, dust, false) \
  X(double, ghost_cut, 0.0) \
  X(int, light_match, 0) \
  X(double, even_denoise, 3.0) \
  X(double, reject_k, 3.0) \
  X(int, local_reach, 0) \
  X(double, local_still, 3.0) \
  X(bool, sky_hold, true) \
  X(double, echo_decay, 0.6) \
  X(bool, echo_clean, false) \
  X(bool, echo_lights, false) \
  X(DustMode, dust_mode, DustMode::Careful) \
  X(bool, flicker, true) \
  X(bool, flicker_local, true) \
  X(int, flicker_window, 15) \
  X(double, real_change, 0.0) \
  X(int, flicker_cells, 30) \
  X(bool, flicker_again, false) \
  X(double, flicker_limit, 0.0) \
  X(Spatial, spatial, Spatial::Pyramid) \
  X(double, luma_amount, 1.0) \
  X(double, chroma_amount, 1.0) \
  X(double, amount, 1.0) \
  X(Triple, by_size, (Triple{1.0, 1.0, 1.0})) \
  X(double, edges, 0.0) \
  X(double, sharpen, 0.0) \
  X(double, grain, 0.0) \
  X(double, star_keep, 0.0) \
  X(bool, deband, true) \
  X(double, dark_fill, 0.0) \
  X(double, star_boost, 1.0) \
  X(int, jxl_effort, 4) \
  X(int, jpg_quality, 95) \
  X(int, heic_quality, 90) \
  X(int, avif_crf, 8) \
  X(int, avif_speed, 6) \
  X(double, jxl_distance, 2.0) \
  X(Device, device, Device::Gpu)

struct Settings {
#define VN_FIELD(T, name, def) T name = def;
  VN_SETTINGS_FIELDS(VN_FIELD)
#undef VN_FIELD
};

inline void validate(const Settings& s) {
  if (!(s.window >= 1 && s.window <= 199))
    throw std::invalid_argument(std::string(tr("window는 1~199 사이여야 합니다: ", "window must be between 1 and 199: ")) + std::to_string(s.window));
  if (!(s.chroma_window >= 0 && s.chroma_window <= 15))
    throw std::invalid_argument(std::string(tr("chroma_window는 0~15 사이여야 합니다: ", "chroma_window must be between 0 and 15: ")) + std::to_string(s.chroma_window));
  if (!(s.strength >= 0.5 && s.strength <= 6.0))
    throw std::invalid_argument(std::string(tr("strength는 0.5~6.0 사이여야 합니다: ", "strength must be between 0.5 and 6.0: ")) + std::to_string(s.strength));
  if (!(s.ghost_cut >= 0.0 && s.ghost_cut <= 6.0))
    throw std::invalid_argument(std::string(tr("ghost_cut는 0.0~6.0 사이여야 합니다: ", "ghost_cut must be between 0.0 and 6.0: ")) + std::to_string(s.ghost_cut));
  if (!(s.light_match >= 0 && s.light_match <= 64))
    throw std::invalid_argument(std::string(tr("light_match는 0~64 사이여야 합니다: ", "light_match must be between 0 and 64: ")) + std::to_string(s.light_match));
  if (!(s.even_denoise >= 0.0 && s.even_denoise <= 5.0))
    throw std::invalid_argument(std::string(tr("even_denoise는 0.0~5.0 사이여야 합니다: ", "even_denoise must be between 0.0 and 5.0: ")) + std::to_string(s.even_denoise));
  if (!(s.reject_k >= 1.5 && s.reject_k <= 6.0))
    throw std::invalid_argument(std::string(tr("reject_k는 1.5~6.0 사이여야 합니다: ", "reject_k must be between 1.5 and 6.0: ")) + std::to_string(s.reject_k));
  if (!(s.echo_decay >= 0.1 && s.echo_decay <= 1.0))
    throw std::invalid_argument(std::string(tr("echo_decay는 0.1~1.0 사이여야 합니다: ", "echo_decay must be between 0.1 and 1.0: ")) + std::to_string(s.echo_decay));
  if (!(s.local_reach >= 0 && s.local_reach <= 124))
    throw std::invalid_argument(std::string(tr("local_reach는 0~124 사이여야 합니다: ", "local_reach must be between 0 and 124: ")) + std::to_string(s.local_reach));
  if (!(s.local_still >= 0.0 && s.local_still <= 10.0))
    throw std::invalid_argument(std::string(tr("local_still는 0.0~10.0 사이여야 합니다: ", "local_still must be between 0.0 and 10.0: ")) + std::to_string(s.local_still));
  if (!(s.flicker_window >= 3 && s.flicker_window <= 31))
    throw std::invalid_argument(std::string(tr("flicker_window는 3~31 사이여야 합니다: ", "flicker_window must be between 3 and 31: ")) + std::to_string(s.flicker_window));
  if (!(s.real_change >= 0.0 && s.real_change <= 1.0))
    throw std::invalid_argument(std::string(tr("real_change는 0.0~1.0 사이여야 합니다: ", "real_change must be between 0.0 and 1.0: ")) + std::to_string(s.real_change));
  if (!(s.flicker_cells >= 2 && s.flicker_cells <= 64))
    throw std::invalid_argument(std::string(tr("flicker_cells는 2~64 사이여야 합니다: ", "flicker_cells must be between 2 and 64: ")) + std::to_string(s.flicker_cells));
  if (!(s.flicker_limit >= 0.0 && s.flicker_limit <= 0.5))
    throw std::invalid_argument(std::string(tr("flicker_limit는 0.0~0.5 사이여야 합니다: ", "flicker_limit must be between 0.0 and 0.5: ")) + std::to_string(s.flicker_limit));
  if (!(s.luma_amount >= 0.0 && s.luma_amount <= 3.0))
    throw std::invalid_argument(std::string(tr("luma_amount는 0.0~3.0 사이여야 합니다: ", "luma_amount must be between 0.0 and 3.0: ")) + std::to_string(s.luma_amount));
  if (!(s.chroma_amount >= 0.0 && s.chroma_amount <= 3.0))
    throw std::invalid_argument(std::string(tr("chroma_amount는 0.0~3.0 사이여야 합니다: ", "chroma_amount must be between 0.0 and 3.0: ")) + std::to_string(s.chroma_amount));
  if (!(s.amount >= 0.0 && s.amount <= 1.0))
    throw std::invalid_argument(std::string(tr("amount는 0.0~1.0 사이여야 합니다: ", "amount must be between 0.0 and 1.0: ")) + std::to_string(s.amount));
  for (double v : s.by_size)
    if (!(v >= 0.0 && v <= 3.0))
      throw std::invalid_argument(std::string(tr("by_size는 0.0~3.0 사이여야 합니다: ", "by_size must be between 0.0 and 3.0: ")) + std::to_string(v));
  if (!(s.edges >= 0.0 && s.edges <= 1.0))
    throw std::invalid_argument(std::string(tr("edges는 0.0~1.0 사이여야 합니다: ", "edges must be between 0.0 and 1.0: ")) + std::to_string(s.edges));
  if (!(s.sharpen >= 0.0 && s.sharpen <= 1.0))
    throw std::invalid_argument(std::string(tr("sharpen는 0.0~1.0 사이여야 합니다: ", "sharpen must be between 0.0 and 1.0: ")) + std::to_string(s.sharpen));
  if (!(s.grain >= 0.0 && s.grain <= 1.0))
    throw std::invalid_argument(std::string(tr("grain는 0.0~1.0 사이여야 합니다: ", "grain must be between 0.0 and 1.0: ")) + std::to_string(s.grain));
  if (!(s.star_keep >= 0.0 && s.star_keep <= 1.0))
    throw std::invalid_argument(std::string(tr("star_keep는 0.0~1.0 사이여야 합니다: ", "star_keep must be between 0.0 and 1.0: ")) + std::to_string(s.star_keep));
  if (!(s.star_boost >= 1.0 && s.star_boost <= 3.0))
    throw std::invalid_argument(std::string(tr("star_boost는 1.0~3.0 사이여야 합니다: ", "star_boost must be between 1.0 and 3.0: ")) + std::to_string(s.star_boost));
  if (!(s.dark_fill >= 0.0 && s.dark_fill <= 5.0))
    throw std::invalid_argument(std::string(tr("dark_fill는 0.0~5.0 사이여야 합니다: ", "dark_fill must be between 0.0 and 5.0: ")) + std::to_string(s.dark_fill));
  if (!(s.jxl_effort >= 1 && s.jxl_effort <= 9))
    throw std::invalid_argument(std::string(tr("jxl_effort는 1~9 사이여야 합니다: ", "jxl_effort must be between 1 and 9: ")) + std::to_string(s.jxl_effort));
  if (!(s.jpg_quality >= 1 && s.jpg_quality <= 100))
    throw std::invalid_argument(std::string(tr("jpg_quality는 1~100 사이여야 합니다: ", "jpg_quality must be between 1 and 100: ")) + std::to_string(s.jpg_quality));
  if (!(s.heic_quality >= 1 && s.heic_quality <= 100))
    throw std::invalid_argument(std::string(tr("heic_quality는 1~100 사이여야 합니다: ", "heic_quality must be between 1 and 100: ")) + std::to_string(s.heic_quality));
  if (!(s.avif_crf >= 0 && s.avif_crf <= 63))
    throw std::invalid_argument(std::string(tr("avif_crf는 0~63 사이여야 합니다: ", "avif_crf must be between 0 and 63: ")) + std::to_string(s.avif_crf));
  if (!(s.avif_speed >= 0 && s.avif_speed <= 8))
    throw std::invalid_argument(std::string(tr("avif_speed는 0~8 사이여야 합니다: ", "avif_speed must be between 0 and 8: ")) + std::to_string(s.avif_speed));
  if (!(s.jxl_distance >= 0.0 && s.jxl_distance <= 15.0))
    throw std::invalid_argument(std::string(tr("jxl_distance는 0.0~15.0 사이여야 합니다: ", "jxl_distance must be between 0.0 and 15.0: ")) + std::to_string(s.jxl_distance));
  if (s.window % 2 == 0) throw std::invalid_argument(tr("겹칠 장 수는 홀수여야 합니다(가운데 장 기준)", "Frames to stack must be odd (centered on the current frame)"));
  if (s.chroma_window && s.chroma_window % 2 == 0) throw std::invalid_argument(tr("색 겹칠 장 수는 0 이거나 홀수여야 합니다", "Color frames to stack must be 0 or odd"));
}

// 화면용 설정 표: key·type(bool/int/float/choice/triple)·default·min·max·choices·rule(odd/zero_or_odd)
inline const char* settingsSchema() {
  return R"VNJSON({"version":1,"keys":[{"key":"window","type":"int","default":7,"min":1,"max":199,"rule":"odd"},{"key":"chroma_window","type":"int","default":0,"min":0,"max":15,"rule":"zero_or_odd"},{"key":"align","type":"choice","default":"sky","choices":["local","none","sky"]},{"key":"stack","type":"choice","default":"similar","choices":["echo","mean","none","reject","similar"]},{"key":"strength","type":"float","default":2.0,"min":0.5,"max":6.0},{"key":"dust","type":"bool","default":false},{"key":"ghost_cut","type":"float","default":0.0,"min":0.0,"max":6.0},{"key":"light_match","type":"int","default":0,"min":0,"max":64},{"key":"even_denoise","type":"float","default":3.0,"min":0.0,"max":5.0},{"key":"reject_k","type":"float","default":3.0,"min":1.5,"max":6.0},{"key":"local_reach","type":"int","default":0,"min":0,"max":124},{"key":"local_still","type":"float","default":3.0,"min":0.0,"max":10.0},{"key":"sky_hold","type":"bool","default":true},{"key":"echo_decay","type":"float","default":0.6,"min":0.1,"max":1.0},{"key":"echo_clean","type":"bool","default":false},{"key":"echo_lights","type":"bool","default":false},{"key":"dust_mode","type":"choice","default":"careful","choices":["careful","fast"]},{"key":"flicker","type":"bool","default":true},{"key":"flicker_local","type":"bool","default":true},{"key":"flicker_window","type":"int","default":15,"min":3,"max":31},{"key":"real_change","type":"float","default":0.0,"min":0.0,"max":1.0},{"key":"flicker_cells","type":"int","default":30,"min":2,"max":64},{"key":"flicker_again","type":"bool","default":false},{"key":"flicker_limit","type":"float","default":0.0,"min":0.0,"max":0.5},{"key":"spatial","type":"choice","default":"pyramid","choices":["none","patch","pyramid"]},{"key":"luma_amount","type":"float","default":1.0,"min":0.0,"max":3.0},{"key":"chroma_amount","type":"float","default":1.0,"min":0.0,"max":3.0},{"key":"amount","type":"float","default":1.0,"min":0.0,"max":1.0},{"key":"by_size","type":"triple","default":[1.0,1.0,1.0],"min":0.0,"max":3.0},{"key":"edges","type":"float","default":0.0,"min":0.0,"max":1.0},{"key":"sharpen","type":"float","default":0.0,"min":0.0,"max":1.0},{"key":"grain","type":"float","default":0.0,"min":0.0,"max":1.0},{"key":"star_keep","type":"float","default":0.0,"min":0.0,"max":1.0},{"key":"deband","type":"bool","default":true},{"key":"dark_fill","type":"float","default":0.0,"min":0.0,"max":5.0},{"key":"star_boost","type":"float","default":1.0,"min":1.0,"max":3.0},{"key":"jxl_effort","type":"int","default":4,"min":1,"max":9},{"key":"jpg_quality","type":"int","default":95,"min":1,"max":100},{"key":"heic_quality","type":"int","default":90,"min":1,"max":100},{"key":"avif_crf","type":"int","default":8,"min":0,"max":63},{"key":"avif_speed","type":"int","default":6,"min":0,"max":8},{"key":"jxl_distance","type":"float","default":2.0,"min":0.0,"max":15.0},{"key":"device","type":"choice","default":"gpu","choices":["both","cpu","gpu"]}]})VNJSON";
}

}  // namespace vn
