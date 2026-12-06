// 섬세하게 자글자글 줄이기 재료 (lab/stack.py match_light · local_noise_cells · even_scale).
// 밝기 칸 맞추기 = 섞기 전 이웃 밝기를 칸마다 이 장에 맞춤(블록마다 맞춘 뒤 누적).
// 고르게 다듬기 = 구역마다 남은 노이즈를 재서 한 장 다듬기 σ 를 점마다 키움(배율 지도는 stack_similar.cpp similar 가
// 만듦).
#pragma once
#include <vector>

#include "plane.h"
#include "stack.h"

namespace vn {

constexpr double EV_LIGHT_SMOOTH = 8; // 칸 평균을 가우스 8칸으로 이음
constexpr double EV_LIGHT_LO = 0.66, EV_LIGHT_HI = 1.5;
constexpr int EV_BLOCK = 32; // 한 장 노이즈를 재는 구역(픽셀)
constexpr float EV_MIN = 0.8f;

// cell 픽셀 칸 평균 격자((h/cell)×(w/cell), 남는 끝은 버림).
PlaneD cellMeans(const Plane& y, int cell);
// 격자를 h×w 로 선형으로 늘림(자리 i → i·(칸 수−1)/(장 크기−1)). rows 판: 장의 [r0, r0 + rows) 줄만.
Plane zoomCells(const PlaneD& g, int h, int w, int r0 = 0, int rows = -1);
// 이웃 밝기 곱 격자: 가우스로 이은 칸 평균의 비(EV_LIGHT_LO~HI). 장이 칸보다 작으면 빈 격자(= 곱 1).
PlaneD lightGain(const PlaneD& refCells, const PlaneD& nbCells);
// im = 장의 [r0, r0 + im.h) 줄(장 h×w): 세 채널에 곱 격자를 늘려 곱함(제자리).
void applyLight(Image& im, const PlaneD& gain, int h, int w, int r0 = 0);
// 통째: 이웃마다 맞춤(제자리). refCells = cellMeans(ref[0], cell).
void matchLight(const PlaneD& refCells, Image& other, int cell);
// 띠 처리판: 이웃 n 장의 곱 격자를 src(k, 줄 범위)로 칸 줄 묶음마다 받아 만듦.
std::vector<PlaneD> lightGainsFrom(const Plane& refY, int n, const RowSource& src, int cell, int chunkRows);
// 구역마다 한 장 밝기 노이즈(|이웃 − 이 장| 아래 20% 지점 ÷ √2) 격자 (h/EV_BLOCK)×(w/EV_BLOCK) 를 채움.
// refY·oY = 장의 [r0, r0 + refY.h) 줄 — 시작 줄이 [a, b) 이고 이 줄들 안에 다 드는 구역 줄만.
void noiseCells(PlaneD& cells, const Plane& refY, const std::vector<const Plane*>& oY, int r0, int a, int b);

} // namespace vn
