/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// Sherbet 화면 배치 기본값 — 순수 로직. tools/sherbet_layout_test.cpp 가 검증한다.
//
// 티켓 A19(3건): 세부 조절 패널 높이가 0 으로 저장돼 패널이 사라졌다(0012), 화면 표시가 엉뚱한 곳에 갔다.
// 그래서 (1) 설정을 읽을 때 패널 높이에 바닥을 두고, (2) [메뉴 배치 초기화] 가 아래 기본값으로 되돌린다.
// 기본값은 여기 한 곳에만 둔다 — runtime.hpp 의 초기값과 초기화 버튼이 같은 숫자를 써야 한다.
// 위치는 전부 화면 비율(0=왼쪽/위, 1=오른쪽/아래)이다.
#pragma once

namespace sherbet
{
	namespace layout
	{
		constexpr float kVariableListHeight = 200.0f; // 홈 아래 세부 조절(변수) 패널 높이 기본
		constexpr float kVariableListMin = 100.0f;    // 이보다 낮으면 패널이 안 보이는 것과 같다
		constexpr float kOsdX = 0.02f, kOsdY = 0.02f; // FPS·시계 표시
		constexpr float kImeX = 0.5f, kImeY = 0.012f; // 한글/영문 표시
		constexpr float kTimerX = 0.5f, kTimerY = 0.05f; // 남은 시간 알약
		constexpr float kSideX = 0.5f, kSideY = 0.2f; // 사이드공지 작은 창
		constexpr float kMagX = 0.5f, kMagY = 0.30f;  // 돋보기 확대창 가운데

		// 설정에서 읽은 패널 높이. 0·음수·말도 안 되게 낮은 값은 바닥으로 올린다(크게 키운 값은 그대로 둔다).
		inline float clamp_variable_height(float h)
		{
			return (h == h && h >= kVariableListMin) ? h : kVariableListMin; // h == h : NaN 거르기
		}
	}
}
