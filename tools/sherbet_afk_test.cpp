/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_afk.hpp 호스트 테스트.
// "가만히 9분이면 경고가 뜨고 움직이면 사라진다" 는 빌드가 통과해도 확인되지 않는다. 여기서 못 박는다.
// 내부 값이 아니라 **화면에 보이는가**(show)로 검사한다.
#include "sherbet_afk.hpp"
#include <cassert>
#include <cstdio>

using namespace sherbet::afk;

static constexpr double kDt = 1.0 / 60.0;

// 한 프레임. 런타임이 하는 순서 그대로(판정 → 표시 타이머) 돌리고, 경고가 화면에 보이는지 돌려준다.
static bool frame(state &st, double t, bool key, int minutes = 9, bool enabled = true)
{
	update(st, t, minutes, enabled, key);
	return sherbet::alarm::tick_visible(st.show, static_cast<float>(kDt));
}

// from 부터 to 직전까지 60fps 로 흘려 보낸다. 그 사이 경고가 보인 프레임 수를 돌려준다.
static int run(state &st, double from, double to, bool key, int minutes = 9, bool enabled = true)
{
	int seen = 0;
	for (double t = from; t < to; t += kDt)
		if (frame(st, t, key, minutes, enabled))
			++seen;
	return seen;
}

// 켜는 순간에는 안 뜨고, 가만히 9분이 지나서야 뜬다.
static void test_warns_after_still_minutes()
{
	state st;
	assert(!frame(st, 1000.0, false));
	assert(seconds_left(st, 1000.0, 9) == 540);
	assert(run(st, 1000.0, 1539.9, false) == 0);
	assert(frame(st, 1540.0, false));
	assert(seconds_left(st, 1540.0, 9) == 0);
}

// 경고는 몇 초 떴다 사라지지 않는다 — 안 움직이면 30분 뒤에도 그대로 떠 있다.
static void test_stays_until_moved()
{
	state st;
	run(st, 0.0, 540.0, false);
	assert(frame(st, 540.0, false));
	const int frames = static_cast<int>((2340.0 - 541.0) / kDt);
	assert(run(st, 541.0, 2340.0, false) >= frames - 1);
	assert(sherbet::alarm::fade_alpha(st.show) == 1.0f); // 흐려지지 않은 채로
}

// 움직이면 경고가 사라지고(늦어도 2초 안), 그때부터 다시 9분을 센다.
static void test_move_clears_and_restarts()
{
	state st;
	run(st, 0.0, 545.0, false);
	assert(frame(st, 545.0, false));
	run(st, 545.0, 546.0, true);           // W 를 1초 누른다
	assert(run(st, 546.0, 548.0, false) < static_cast<int>(2.0 / kDt)); // 사라지는 중
	assert(!frame(st, 548.0, false));      // 2초 뒤엔 안 보인다
	assert(seconds_left(st, 548.0, 9) > 530);
	assert(run(st, 548.0, 1085.0, false) == 0);   // 546 에 뗐으니 1086 까지는 조용하다
	assert(frame(st, 1086.5, false));
}

// 가만히 서서 채팅만 친다 — 0.1초짜리 눌림(ㅈ·ㅁ·ㄴ·ㅇ)을 2초마다 쳐도 9분에 경고가 뜬다.
static void test_typing_taps_do_not_reset()
{
	state st;
	bool seen = false;
	for (double t = 0.0; t < 541.0; t += kDt)
	{
		const double phase = t - 2.0 * static_cast<int>(t / 2.0);
		seen = frame(st, t, phase < 0.1);
	}
	assert(seen);
}

// 계속 움직이는 동안(30분 운전)은 한 번도 안 뜬다. 멈춘 뒤 9분이 지나야 뜬다.
static void test_never_warns_while_moving()
{
	state st;
	assert(run(st, 0.0, 1800.0, true) == 0);
	assert(run(st, 1800.0, 2339.0, false) == 0);
	assert(frame(st, 2340.5, false));
}

// 로딩 화면으로 10분 멈췄다 와도 실제 시간으로 센다 — 돌아온 프레임에 바로 뜬다.
static void test_long_stall_counts_real_time()
{
	state st;
	assert(!frame(st, 0.0, false));
	assert(frame(st, 600.0, false));
}

// 끄면 세던 것을 지운다. 다시 켰을 때 옛 시각으로 바로 뜨지 않고 처음부터 센다.
static void test_disable_resets()
{
	state st;
	run(st, 0.0, 500.0, false);
	assert(!frame(st, 500.0, false, 9, false));
	assert(seconds_left(st, 500.0, 9) == -1);
	assert(!frame(st, 5000.0, false));     // 다시 켠 순간 — 안 뜬다
	assert(seconds_left(st, 5000.0, 9) == 540);
}

// 떠 있는 채로 끄면 붙어 있지 않고 사라진다.
static void test_disable_hides_warning()
{
	state st;
	run(st, 0.0, 541.0, false);
	assert(frame(st, 541.0, false));
	run(st, 541.0, 543.0, false, 9, false);
	assert(!frame(st, 543.0, false, 9, false));
}

// ini 를 손으로 0·음수·엄청 큰 값으로 고쳐도 켜자마자 경고가 붙지 않는다.
static void test_clamp_minutes()
{
	assert(clamp_minutes(0) == kMinMinutes);
	assert(clamp_minutes(-3) == kMinMinutes);
	assert(clamp_minutes(99999) == kMaxMinutes);
	assert(clamp_minutes(9) == 9);
	state st;
	assert(run(st, 0.0, 59.0, false, 0) == 0);    // 0 → 1분
	assert(frame(st, 60.5, false, 0));
}

int main()
{
	test_warns_after_still_minutes();
	test_stays_until_moved();
	test_move_clears_and_restarts();
	test_typing_taps_do_not_reset();
	test_never_warns_while_moving();
	test_long_stall_counts_real_time();
	test_disable_resets();
	test_disable_hides_warning();
	test_clamp_minutes();
	std::puts("sherbet_afk_test: all passed");
	return 0;
}
