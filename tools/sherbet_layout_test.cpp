/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_layout.hpp 호스트 테스트 — 사라진 세부 조절 패널(높이 0)이 다시 보이는가, 기본 위치가 화면 안인가.
#include "sherbet_layout.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>

using namespace sherbet::layout;

int main()
{
	// 티켓 0012: 높이 0 으로 저장 → 다시 읽으면 보이는 높이
	assert(clamp_variable_height(0.0f) == kVariableListMin);
	assert(clamp_variable_height(-50.0f) == kVariableListMin);
	assert(clamp_variable_height(std::nanf("")) == kVariableListMin);
	assert(clamp_variable_height(12.0f) == kVariableListMin);
	// 사용자가 고른 보통 높이·큰 높이는 건드리지 않는다
	assert(clamp_variable_height(108.0f) == 108.0f);
	assert(clamp_variable_height(500.0f) == 500.0f);
	assert(kVariableListHeight >= kVariableListMin);
	// 기본 위치는 전부 화면 안(0..1)
	for (float v : { kOsdX, kOsdY, kImeX, kImeY, kTimerX, kTimerY, kSideX, kSideY, kMagX, kMagY })
		assert(v >= 0.0f && v <= 1.0f);
	std::puts("sherbet_layout_test: OK");
	return 0;
}
