// 처리기 안쪽(render.cpp·render_sky.cpp 가 같이 씀): 한 장 준비 상태와 하늘 맞추기 도우미
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "render.h"

namespace vn {

struct Renderer::Job {
  int t = 0;
  // 16비트 보관이면 풀어 쓴 가운데 장. ref 가 가리키므로 Job 이 옮겨져도 주소가 그대로여야 함(make_shared 로 옮김)
  std::unique_ptr<Image> refOwned = std::make_unique<Image>();
  const Image* ref = nullptr;
  std::vector<Image> owned; // 맞춘 이웃(또는 16비트에서 풀어 쓴 장)
  Frames nb;
  Plane sky;
  Plane sharp; // 별 둘레(하늘 쪽을 3차로 옮기는 곳), 하늘 맞추기일 때만
  std::unique_ptr<Image>
      cleaned;  // 잡티 지우기·어두운 점 메우기 한 가운데 장(GPU 섬세하게 — 섞기는 이것 기준, Job 이 옮겨져도 그대로)
  Image merged; // 준비에서 겹치기까지 끝난 경우
  Plane scale;  // 고르게 다듬기 σ 배율 지도(끔이면 빔)
  std::shared_ptr<SimilarPrep> prep; // GPU 섬세하게: 섞기는 마무리에서
  std::optional<OutSpec> out;        // 있으면 마무리에서 저장 코드값·미리보기까지
  int nbCount = 0;                   // 섞은 이웃 수(바뀌면 노이즈 표를 다시 잼)
  int zoneR = 0;                     // 제자리 물체 고르기 구역 폭(없으면 0)
};

// 이웃 장 번호 차례대로 하늘·땅 움직임
std::vector<const SkyGround*> skyGroundsOf(const std::map<int, SkyGround>& sg, const std::vector<int>& js);

} // namespace vn
