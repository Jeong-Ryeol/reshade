/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// Sherbet 자리비움 알리미 — 가만히 있은 시간 판정 순수 로직.
//
// 가만히 서 있으면 자리비움으로 넘기는 서버가 있다(근무 시간이 안 쌓인다). 정한 시간(기본 9분)
// 동안 안 움직이면 화면에 경고를 띄워, 넘어가기 전에 한 번 움직이게 해 준다.
// 캐릭터를 대신 움직이지 않는다. 알려 주기만 한다.
//
// ⚠️ 리쉐이드는 캐릭터 위치를 모른다. '움직였다' = 이동 키를 kHoldSeconds 넘게 **이어서** 눌렀다.
//    짧은 눌림을 빼는 이유: 가만히 서서 채팅만 치는 사람이 ㅈ·ㅁ·ㄴ·ㅇ(W·A·S·D 자리)을 칠 때마다
//    타이머가 풀리면 경고가 영영 안 뜬다. 늦게 뜨는 쪽이 일찍 뜨는 쪽보다 훨씬 나쁘다.
// ⚠️ 경고는 몇 초 떴다 사라지지 않는다. **움직일 때까지** 떠 있다 — 졸거나 딴 데를 보다 놓치면
//    알림의 뜻이 없다. 움직이면 kLinger 안에 흐려지며 사라지고 처음부터 다시 센다.
//
// 시각은 호출자가 넣어 준다(단조 시계, 초). 그래야 테스트가 임의의 시각을 먹일 수 있다.
#pragma once

#include "sherbet_alarm.hpp"
#include <cmath>

namespace sherbet
{
	namespace afk
	{
		constexpr int kMinMinutes = 1;
		constexpr int kMaxMinutes = 120;
		constexpr int kDefaultMinutes = 9;

		// 이동 키를 이만큼 이어서 눌러야 움직인 것으로 친다. 타자는 한 글자에 0.1초 안팎이다.
		constexpr double kHoldSeconds = 0.3;
		// 경고가 떠 있는 동안 show.remaining 을 이 값으로 채워 둔다. 움직이면 여기서부터 흘러
		// 마지막 1초에 흐려진다(alarm::fade_alpha).
		constexpr float kLinger = 1.2f;

		// 손으로 고친 ini 가 0 이나 음수여도 켜자마자 경고가 붙어 있는 상태가 되지 않게 여기서 막는다.
		inline int clamp_minutes(int minutes)
		{
			return minutes < kMinMinutes ? kMinMinutes : (minutes > kMaxMinutes ? kMaxMinutes : minutes);
		}

		// 세션 상태. config 로 왕복하지 않는다 — 게임을 켤 때마다 처음부터 센다.
		struct state
		{
			// 마지막으로 움직인 시각(단조 시계, 초). 음수 = 아직 세기 전.
			double still_since = -1.0;
			// 이동 키를 누르기 시작한 시각. 음수 = 안 누르는 중.
			double hold_since = -1.0;
			// 화면 표시 상태(남은 시간·페이드). 일일 알림과 같은 것을 쓴다.
			alarm::state show;
		};

		// 매 프레임 부른다. 경고를 띄워야 하는 동안 true 를 돌려주고 show 를 채워 둔다.
		//
		//   move_key_down = 이동 키가 지금 눌려 있고, 그 키가 게임에 들어가고 있는가
		//
		// 규칙:
		//  * **켜는 순간에는 안 뜬다.** 그때부터 센다.
		//  * 실제 시간으로 센다. 로딩 화면으로 프레임이 멈췄다 와도 그동안 가만히 있은 것이다.
		//  * 꺼져 있으면 세던 것을 지운다 — 다시 켰을 때 옛 시각으로 바로 뜨지 않게.
		//    (show 는 건드리지 않는다. 떠 있던 경고는 흐려지며 사라지고, 테스트 버튼은 꺼진 채로도 보인다.)
		inline bool update(state &st, double now, int minutes, bool enabled, bool move_key_down)
		{
			if (!enabled)
			{
				st.still_since = -1.0;
				st.hold_since = -1.0;
				return false;
			}

			if (st.still_since < 0.0)
				st.still_since = now;

			if (move_key_down)
			{
				if (st.hold_since < 0.0)
					st.hold_since = now;
				if (now - st.hold_since >= kHoldSeconds)
					st.still_since = now;
			}
			else
			{
				st.hold_since = -1.0;
			}

			if (now - st.still_since < clamp_minutes(minutes) * 60.0)
				return false;

			st.show.remaining = kLinger;
			return true;
		}

		// 경고까지 남은 초(올림). 경고 중이면 0, 세기 전이면 -1.
		inline int seconds_left(const state &st, double now, int minutes)
		{
			if (st.still_since < 0.0)
				return -1;
			const double d = st.still_since + clamp_minutes(minutes) * 60.0 - now;
			return d <= 0.0 ? 0 : static_cast<int>(std::ceil(d));
		}
	}
}
