/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_phone.hpp 호스트 테스트.
// "K 로 휴대폰을 열면 Alt 가 한 번 눌린다, 채팅에 ㅏ 를 칠 땐 안 눌린다" 는 빌드가 통과해도 확인되지 않는다.
// 내부 값이 아니라 **게임에 들어가는 Alt**(누름·뗌 횟수와 시각)로 검사한다.
#include "sherbet_phone.hpp"
#include <cassert>
#include <cstdio>
#include <functional>
#include <vector>

using namespace sherbet::phone;

struct sent
{
	long long t;
	action a;
};

// 한 프레임의 사용자 쪽 상황. 키는 '이번 프레임에 누른 키' 하나(0 = 없음).
struct input
{
	unsigned int key = 0;
	bool cursor = false, focus = true, modifier = false, whisper = false, enabled = true;
	bool move = false; // W 를 누르고 있다
};

// 세션 상태 — 판정 상태 + 채팅이 열려 있다고 보는 중인지(입력 쪽이 들고 있는 값).
struct session
{
	state st;
	bool chat = false;
};

// 런타임이 하는 순서 그대로 한 프레임을 돌린다: 창 스레드가 누른 키로 채팅 상태를 따라가고(input_windows.cpp),
// 렌더 스레드가 그 값을 읽어 판정한다(sherbet_phone_tick).
static action step(session &s, long long t, const input &in)
{
	if (in.key != 0)
		s.chat = chat_after_key(s.chat, sherbet::ime::default_chat_keys(), in.key);
	const bool mv[sherbet::ime::kMoveKeys] = { in.move, false, false, false };
	if (chat_ended_by_moving(s.st, t, s.chat, mv))
		s.chat = false;

	frame f;
	f.enabled = in.enabled;
	f.key_pressed = in.key == kPhoneKey;
	f.typing = s.chat || in.whisper;
	f.cursor_visible = in.cursor;
	f.can_send = in.focus;
	f.modifier_down = in.modifier;
	return tick(s.st, t, f);
}

// from 부터 to 직전까지 dt 간격으로 흘려 보내며 게임에 들어간 Alt 를 모은다. at(t) 가 그 프레임의 상황을 준다.
static std::vector<sent> run(session &st, long long from, long long to, const std::function<input(long long)> &at, long long dt = 7)
{
	std::vector<sent> out;
	for (long long t = from; t < to; t += dt)
		if (const action a = step(st, t, at(t)); a != action::none)
			out.push_back({ t, a });
	return out;
}

// t0 에 키 하나를 누르는 상황(그 프레임에만).
static std::function<input(long long)> tap(long long t0, unsigned int key, input base = {})
{
	return [=](long long t) { input in = base; if (t == t0) in.key = key; return in; };
}

static void expect_one_press(const std::vector<sent> &s)
{
	assert(s.size() == 2);
	assert(s[0].a == action::press && s[1].a == action::release);
}

// K 를 누르면 잠깐 뒤 Alt 가 딱 한 번 눌렸다가 떼어진다. 누르고 있는 시간은 게임이 한 프레임은 볼 만큼 길다.
static void test_k_presses_alt_once()
{
	session st;
	const std::vector<sent> s = run(st, 1000, 3000, tap(1000, 'K'));
	expect_one_press(s);
	assert(s[0].t - 1000 >= kOpenWaitMs && s[0].t - 1000 < kOpenWaitMs + 20);
	assert(s[1].t - s[0].t >= kKeyHoldMs);
}

// FPS 가 낮아도(프레임 100ms) 누름과 뗌이 같은 프레임에 나가지 않는다.
static void test_low_fps_press_and_release_on_different_frames()
{
	session st;
	const std::vector<sent> s = run(st, 1000, 3000, tap(1000, 'K'), 100);
	expect_one_press(s);
	assert(s[1].t > s[0].t);
}

// 채팅(T)을 열고 ㅏ(K)를 여러 번 쳐도 Alt 는 한 번도 안 눌린다. Enter 로 닫은 뒤의 K 는 눌린다.
static void test_typing_k_in_chat_sends_nothing()
{
	session st;
	const std::vector<sent> s = run(st, 1000, 6000, [](long long t) {
		input in;
		if (t == 1000) in.key = 'T';
		if (t == 1210 || t == 1497 || t == 1798 || t == 2400) in.key = 'K';
		if (t == 3002) in.key = sherbet::ime::kVkReturn;
		return in;
	});
	assert(s.empty());
	expect_one_press(run(st, 6000, 8000, tap(6000, 'K')));
}

// Esc 로 닫아도, F9(이모트)를 같은 키로 닫아도 그 뒤의 K 는 눌린다.
static void test_chat_closed_by_escape_or_toggle_key()
{
	session st;
	assert(run(st, 1000, 3000, [](long long t) {
		input in;
		if (t == 1000) in.key = 'T';
		if (t == 1497) in.key = 'K';
		if (t == 2001) in.key = sherbet::ime::kVkEscape;
		return in;
	}).empty());
	expect_one_press(run(st, 3000, 5000, tap(3000, 'K')));

	session st2;
	assert(run(st2, 1000, 3000, [](long long t) {
		input in;
		if (t == 1000 || t == 2001) in.key = 0x78; // F9 로 열고 F9 로 닫는다
		if (t == 1497) in.key = 'K';
		return in;
	}).empty());
	expect_one_press(run(st2, 3000, 5000, tap(3000, 'K')));
}

// 채팅을 마우스로 닫으면 Enter 도 Esc 도 안 온다. 그 뒤 걸어 다니면(W 를 길게) 채팅이 끝난 것으로 보고 K 가 다시 눌린다.
// 채팅 중에 ㅈ(W)을 톡톡 치는 것으로는 끝난 것으로 보지 않는다.
static void test_chat_closed_by_mouse_then_walking()
{
	session st;
	assert(run(st, 1000, 3000, [](long long t) {
		input in;
		if (t == 1000) in.key = 'T';
		in.move = (t >= 1203 && t < 1301) || (t >= 1700 && t < 1798); // 0.1초짜리 ㅈ 두 번
		if (t == 2001) in.key = 'K';
		return in;
	}).empty());
	assert(run(st, 3000, 4000, [](long long t) { input in; in.move = t >= 3101 && t < 3703; return in; }).empty());
	expect_one_press(run(st, 4000, 6000, tap(4000, 'K')));
}

// 귓속말 창에서 치는 중이면 안 눌린다.
static void test_whisper_sends_nothing()
{
	session st;
	input base;
	base.whisper = true;
	assert(run(st, 1000, 3000, tap(1000, 'K', base)).empty());
}

// 커서가 이미 떠 있으면 안 눌린다(휴대폰 입력칸·가게 화면에 글을 치는 중이거나, 이미 켠 커서).
static void test_cursor_already_visible_sends_nothing()
{
	session st;
	input base;
	base.cursor = true;
	assert(run(st, 1000, 3000, tap(1000, 'K', base)).empty());
}

// K 를 누른 직후 커서가 저절로 떴으면(K 가 연 것이 커서 있는 창) 안 눌린다 — 눌렀다면 그 커서를 껐을 것이다.
static void test_cursor_appears_before_alt_sends_nothing()
{
	session st;
	assert(run(st, 1000, 3000, [](long long t) {
		input in;
		if (t == 1000) in.key = 'K';
		in.cursor = t >= 1070;
		return in;
	}).empty());
}

// Alt 가 나가 커서가 뜬 뒤 K 를 또 눌러도(휴대폰 닫기) Alt 는 다시 안 나간다.
static void test_second_k_with_cursor_on_sends_nothing()
{
	session st;
	const std::vector<sent> s = run(st, 1000, 5000, [](long long t) {
		input in;
		if (t == 1000 || t == 3002) in.key = 'K';
		in.cursor = t >= 1300 && t < 3100; // Alt 뒤 커서가 떴다가, 두 번째 K 로 휴대폰이 닫히며 꺼진다
		return in;
	});
	expect_one_press(s);
	assert(s[0].t < 1300);
}

// K 를 빠르게 두 번 눌러도 Alt 는 한 번이다.
static void test_double_k_sends_once()
{
	session st;
	expect_one_press(run(st, 1000, 3000, [](long long t) {
		input in;
		if (t == 1000 || t == 1063) in.key = 'K';
		return in;
	}));
}

// Shift 를 누르고 달리는 중이면 뗄 때까지 미룬다(Alt+Shift = 자판 전환). 떼면 그때 눌린다.
static void test_waits_for_modifier_release()
{
	session st;
	const std::vector<sent> s = run(st, 1000, 4000, [](long long t) {
		input in;
		if (t == 1000) in.key = 'K';
		in.modifier = t < 1700;
		return in;
	});
	expect_one_press(s);
	assert(s[0].t >= 1700);
}

// Shift 를 계속 누르고 있으면 그만둔다. 한참 뒤 Shift 를 떼도 뜬금없이 눌리지 않는다.
static void test_gives_up_when_modifier_held()
{
	session st;
	assert(run(st, 1000, 9000, [](long long t) {
		input in;
		if (t == 1000) in.key = 'K';
		in.modifier = t < 5004;
		return in;
	}).empty());
}

// K 를 누르고 바로 다른 프로그램으로 갔으면 안 눌린다(Alt 가 카톡에 들어간다). 돌아와도 뒤늦게 안 눌린다.
static void test_focus_lost_sends_nothing()
{
	session st;
	assert(run(st, 1000, 4000, [](long long t) {
		input in;
		if (t == 1000) in.key = 'K';
		in.focus = t < 1070 || t >= 2001;
		return in;
	}).empty());
}

// 꺼져 있으면 아무것도 안 한다. 기다리는 중에 끄면 안 눌린다.
static void test_disabled_sends_nothing()
{
	session st;
	input off;
	off.enabled = false;
	assert(run(st, 1000, 3000, tap(1000, 'K', off)).empty());

	session st2;
	assert(run(st2, 1000, 3000, [](long long t) {
		input in;
		if (t == 1000) in.key = 'K';
		in.enabled = t < 1070;
		return in;
	}).empty());
}

// Alt 를 누른 채로 옵션을 끄거나 다른 창으로 가도 반드시 뗀다 — 안 떼면 게임에 눌린 채로 남는다.
static void test_always_releases()
{
	session st;
	const std::vector<sent> s = run(st, 1000, 3000, [](long long t) {
		input in;
		if (t == 1000) in.key = 'K';
		if (t >= 1175) in.enabled = false, in.focus = false; // 누른 직후
		return in;
	});
	expect_one_press(s);
}

int main()
{
	test_k_presses_alt_once();
	test_low_fps_press_and_release_on_different_frames();
	test_typing_k_in_chat_sends_nothing();
	test_chat_closed_by_escape_or_toggle_key();
	test_chat_closed_by_mouse_then_walking();
	test_whisper_sends_nothing();
	test_cursor_already_visible_sends_nothing();
	test_cursor_appears_before_alt_sends_nothing();
	test_second_k_with_cursor_on_sends_nothing();
	test_double_k_sends_once();
	test_waits_for_modifier_release();
	test_gives_up_when_modifier_held();
	test_focus_lost_sends_nothing();
	test_disabled_sends_nothing();
	test_always_releases();
	std::puts("sherbet_phone_test: all passed");
	return 0;
}
