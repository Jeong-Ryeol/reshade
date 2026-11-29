/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_ime.hpp 호스트 테스트 — 실제 플레이 순서(T → 한글로 채팅 → Enter → 무빙)대로 흘려 본다.
#include "sherbet_ime.hpp"
#include <cassert>
#include <cstdio>
#include <iterator>

using namespace sherbet::ime;

static action down(state &st, unsigned int vk, bool korean_on_chat = true, bool blocking = false, bool requested = false, bool enabled = true)
{
	return on_key_down(st, enabled, korean_on_chat, 'T', vk, blocking, requested);
}
static action up(state &st, unsigned int vk, bool blocking = false, bool enabled = true)
{
	return on_key_up(st, enabled, vk, blocking);
}

// T 로 채팅을 열면 한글, Enter 를 떼면 영문. 무빙 키는 건드리지 않는다.
static void test_chat_cycle()
{
	state st;
	assert(down(st, 'W') == action::none && up(st, 'W') == action::none);
	assert(down(st, 'T') == action::to_korean);
	assert(up(st, 'T') == action::none);
	assert(down(st, 'A') == action::none && up(st, 'A') == action::none); // 채팅 중 ㅁ
	assert(down(st, 'T') == action::none);                                // 채팅 중 ㅅ
	assert(down(st, kVkReturn) == action::none);                          // 누를 땐 아직 안 바꾼다
	assert(up(st, kVkReturn) == action::to_english);
	assert(down(st, 'D') == action::none && up(st, 'D') == action::none);
	assert(!st.chat_open);
}

// 빠른 입력: T 를 떼기 전에 다음 글자를 눌러도 이미 한글이다(첫 글자가 영문으로 안 들어간다).
static void test_fast_typing_after_t()
{
	state st;
	assert(down(st, 'T') == action::to_korean); // 누르는 순간
	assert(down(st, 'D') == action::none);      // T 를 떼기 전 다음 글자
	assert(up(st, 'T') == action::none);
	assert(st.chat_open);
}

// Enter→T 연타: Enter 를 떼기 전에 새 채팅을 열면 영문으로 되돌리지 않는다.
static void test_enter_then_t_overlap()
{
	state st;
	assert(down(st, 'T') == action::to_korean);
	assert(down(st, kVkReturn) == action::none);
	assert(down(st, 'T') == action::to_korean); // 새 채팅
	assert(up(st, kVkReturn) == action::none);  // 영문 전환 취소됨
	assert(up(st, 'T') == action::none);
	assert(st.chat_open);
	assert(down(st, kVkReturn) == action::none);
	assert(up(st, kVkReturn) == action::to_english);
}

// Esc 로 채팅을 닫아도 영문.
static void test_escape_closes()
{
	state st;
	assert(down(st, 'T') == action::to_korean);
	assert(down(st, kVkEscape) == action::none);
	assert(up(st, kVkEscape) == action::to_english);
	assert(down(st, 'T') == action::to_korean); // 다음 채팅도 다시 한글
}

// 같은 이벤트가 두 번 와도(raw + WM_KEY*) 결과가 같다.
static void test_duplicate_events()
{
	state st;
	assert(down(st, 'T') == action::to_korean);
	assert(down(st, 'T') == action::none);
	assert(down(st, kVkReturn) == action::none);
	assert(down(st, kVkReturn) == action::none);
	assert(up(st, kVkReturn) == action::to_english);
	assert(up(st, kVkReturn) == action::none);
	assert(!st.chat_open && !st.english_on_release);
}

// 채팅 키를 꾹 누르고 있어도(키 반복) 한 번만.
static void test_key_repeat()
{
	state st;
	assert(down(st, 'T') == action::to_korean);
	for (int i = 0; i < 20; ++i)
		assert(down(st, 'T') == action::none);
}

// '채팅 열 때 한글' 을 끄면 T 는 아무것도 안 하고, Enter·Esc 영문 전환만 남는다.
static void test_korean_on_chat_off()
{
	state st;
	assert(down(st, 'T', false) == action::none);
	assert(st.chat_open);
	assert(down(st, kVkReturn, false) == action::none);
	assert(up(st, kVkReturn) == action::to_english);
}

// 꺼져 있거나, 셰르벳 메뉴가 키보드를 잡고 있으면(우리 입력칸에 한글 입력 중) 아무것도 안 한다.
static void test_disabled_and_blocking()
{
	state st;
	assert(down(st, 'T', true, false, false, false) == action::none);
	assert(down(st, kVkReturn, true, false, false, false) == action::none);
	assert(up(st, kVkReturn, false, false) == action::none);
	assert(down(st, 'T', true, true) == action::none);
	assert(down(st, kVkReturn, true, true) == action::none);
	assert(up(st, kVkReturn, true) == action::none);
	assert(!st.chat_open && !st.english_on_release);
}

// 메뉴를 닫으며 요청한 영문 전환은 다음 키 누름에서 일어난다. 그 키가 채팅 키면 채팅이 열리니 한글.
static void test_requested_english()
{
	state st;
	assert(down(st, 'T') == action::to_korean);
	assert(down(st, 'W', true, false, true) == action::to_english);
	assert(!st.chat_open);
	state st2;
	assert(down(st2, 'T', true, false, true) == action::to_korean);
	state st3;
	assert(down(st3, 'T', false, false, true) == action::to_english); // 채팅 한글 끔
	state st4;
	assert(down(st4, kVkReturn, true, false, true) == action::to_english);
}

// 채팅 키를 0(없음)으로 두면 T 를 눌러도 반응하지 않는다.
static void test_no_chat_key()
{
	state st;
	assert(on_key_down(st, true, true, 0, 'T', false, false) == action::none);
	assert(on_key_down(st, true, true, 0, kVkReturn, false, false) == action::none);
	assert(on_key_up(st, true, kVkReturn, false) == action::to_english);
}

// 무빙·자주 누르는 키에서는 입력기를 읽지 않는다(호출 자체가 빠른 입력을 붙잡지 않게).
static void test_reads_ime_only_rare_keys()
{
	const unsigned int busy[] = { 'W', 'A', 'S', 'D', ' ', 0x10 /*Shift*/, 0x11 /*Ctrl*/, 'E', 'F', 'R', 'Q', 'C', 'X', 'G' };
	for (unsigned int vk : busy)
		assert(!reads_ime(vk, 'T'));
	assert(reads_ime('T', 'T'));
	assert(reads_ime(kVkReturn, 'T') && reads_ime(kVkEscape, 'T') && reads_ime(kVkHangul, 'T'));
	assert(!reads_ime('T', 0));
}

// 채팅 키 2(기본 F7): 어느 키로 열어도 한글, Enter 면 영문. 0 이면 그 키는 아무 일도 안 한다.
static void test_second_chat_key()
{
	const unsigned int f7 = kDefaultChatKey2;
	state st;
	assert(on_key_down(st, true, true, 'T', f7, false, false, f7) == action::to_korean);
	assert(up(st, f7) == action::none);
	assert(on_key_down(st, true, true, 'T', 'T', false, false, f7) == action::none); // 이미 열림(채팅 중 ㅅ)
	assert(on_key_down(st, true, true, 'T', kVkReturn, false, false, f7) == action::none);
	assert(up(st, kVkReturn) == action::to_english);
	assert(on_key_down(st, true, true, 'T', 'T', false, false, f7) == action::to_korean); // T 로도 여전히
	state off;
	assert(on_key_down(off, true, true, 'T', f7, false, false, 0) == action::none);    // 키 2 안 씀
	assert(reads_ime(f7, 'T', f7) && !reads_ime(f7, 'T', 0) && !reads_ime('W', 'T', f7));
}

// 채팅 키 목록(T·F7·F9·F10): 아무 키로 열어도 한글. F키로 연 창을 같은 F키로 다시 닫으면 영문.
// T 는 채팅 중에 다시 눌러도(글자 'ㅅ') 닫지 않는다.
static void test_key_list_and_toggle()
{
	const chat_keys keys = default_chat_keys();
	const unsigned int f9 = 0x78, f10 = 0x79;
	state st;
	assert(on_key_down(st, true, true, keys, f9, false, false) == action::to_korean);   // 이모트 열기
	assert(on_key_down(st, true, true, keys, 'A', false, false) == action::none);       // 검색어 입력
	assert(on_key_down(st, true, true, keys, f9, false, false) == action::to_english);  // F9 로 닫기
	assert(!st.chat_open);
	assert(on_key_down(st, true, true, keys, 'W', false, false) == action::none);
	assert(on_key_down(st, true, true, keys, f10, false, false) == action::to_korean);  // 치장
	assert(on_key_down(st, true, true, keys, kVkEscape, false, false) == action::none);
	assert(on_key_up(st, true, kVkEscape, false) == action::to_english);               // Esc 로 닫기
	assert(on_key_down(st, true, true, keys, 'T', false, false) == action::to_korean);
	assert(on_key_down(st, true, true, keys, 'T', false, false) == action::none);       // 채팅 중 'ㅅ' — 안 닫는다
	assert(st.chat_open);
	assert(reads_ime(f10, keys) && !reads_ime('W', keys));

	// 설정 파일 정리: 0·중복·범위 밖을 버리고 순서는 지킨다
	const unsigned int raw[] = { 0, 'T', 0x76, 'T', 300, 0x78, 0 };
	const chat_keys c = sanitize_chat_keys(std::begin(raw), std::end(raw));
	assert(c.k[0] == 'T' && c.k[1] == 0x76 && c.k[2] == 0x78 && c.k[3] == 0);
}

// Shift+Alt(윈도우 자판 전환 단축키 — 서버에 따라 1인칭 전환)를 떼면 영문. 채팅 중엔 그대로.
// Shift 만(달리기)·Alt 만(오른쪽 Alt 를 한/영으로 쓰는 키보드)은 건드리지 않는다.
static void test_alt_shift()
{
	state st;
	assert(down(st, kVkShift) == action::none && down(st, kVkMenu) == action::none);
	assert(up(st, kVkMenu) == action::to_english);
	assert(up(st, kVkShift) == action::none);

	assert(down(st, kVkMenu) == action::none && down(st, kVkShift) == action::none); // 반대 순서
	assert(up(st, kVkShift) == action::to_english);
	assert(up(st, kVkMenu) == action::none);

	for (int i = 0; i < 5; ++i)
		assert(down(st, kVkShift) == action::none); // 달리는 중(키 반복)
	assert(down(st, kVkMenu) == action::none);
	assert(down(st, kVkMenu) == action::none);      // raw + WM_SYSKEYDOWN 두 번
	assert(up(st, kVkMenu) == action::to_english);   // Shift 를 계속 누르고 있어도 바로
	assert(up(st, kVkMenu) == action::none);         // 두 번째 떼기
	assert(down(st, kVkShift) == action::none);
	assert(up(st, kVkShift) == action::none);

	assert(down(st, kVkShift) == action::none && up(st, kVkShift) == action::none);
	assert(down(st, kVkMenu) == action::none && up(st, kVkMenu) == action::none);

	state chat;
	assert(down(chat, 'T') == action::to_korean);
	assert(down(chat, kVkShift) == action::none && down(chat, kVkMenu) == action::none);
	assert(up(chat, kVkMenu) == action::none && up(chat, kVkShift) == action::none);
	assert(chat.chat_open);

	state menu; // 셰르벳 메뉴가 키보드를 잡고 있을 때 눌렀으면 나중에 Shift 만 떼도 안 바꾼다
	assert(down(menu, kVkShift, true, true) == action::none && down(menu, kVkMenu, true, true) == action::none);
	assert(up(menu, kVkMenu, true) == action::none);
	assert(up(menu, kVkShift) == action::none);
	assert(!menu.shift_down && !menu.alt_down && !menu.alt_shift);
}

static action click(state &st, bool in_area, bool blocking = false, bool enabled = true)
{
	return on_click(st, enabled, true, in_area, blocking);
}

// 귓속말: T 로 채팅을 열고 귓속말 버튼 자리를 누르면, Enter 로 보내도 한글 그대로다. Esc 로 닫으면 영문.
static void test_whisper_keeps_korean_on_enter()
{
	state st;
	assert(down(st, 'T') == action::to_korean);
	assert(up(st, 'T') == action::none);
	assert(click(st, true) == action::to_korean);
	assert(st.whisper);
	for (int i = 0; i < 3; ++i) // 귓속말 세 번 — 예전엔 두 번째부터 영문이었다
	{
		assert(down(st, 'D') == action::none && up(st, 'D') == action::none);
		assert(down(st, kVkReturn) == action::none);
		assert(up(st, kVkReturn) == action::none);
		assert(st.whisper && st.chat_open);
	}
	assert(down(st, kVkEscape) == action::none);
	assert(up(st, kVkEscape) == action::to_english);
	assert(!st.whisper && !st.chat_open);
	// 닫은 뒤의 일반 채팅은 예전 그대로 Enter 에 영문
	assert(down(st, 'T') == action::to_korean);
	assert(down(st, kVkReturn) == action::none);
	assert(up(st, kVkReturn) == action::to_english);
}

// 채팅이 안 열려 있을 때 그 자리를 눌러도(게임 중 사격) 귓속말로 보지 않는다 — 한글이 되면 무빙이 밀린다.
static void test_whisper_click_needs_open_chat()
{
	state st;
	assert(click(st, true) == action::none && !st.whisper);
	// 일반 채팅을 Enter 로 끝낸 뒤에 누른 것도 아니다
	down(st, 'T');
	down(st, kVkReturn);
	assert(up(st, kVkReturn) == action::to_english);
	assert(click(st, true) == action::none && !st.whisper);
	// 채팅은 열었지만 다른 곳을 눌렀다 / 메뉴가 입력을 잡고 있다 / 옵션이 꺼져 있다
	down(st, 'T');
	assert(click(st, false) == action::none && !st.whisper);
	assert(click(st, true, true) == action::none && !st.whisper);
	assert(click(st, true, false, false) == action::none && !st.whisper);
	// 그 상태의 Enter 는 예전 그대로 영문
	down(st, kVkReturn);
	assert(up(st, kVkReturn) == action::to_english);
}

// 같은 클릭이 두 번 와도(raw input + WM_LBUTTONDOWN) 결과가 같다.
// 귓속말 창 안의 다른 곳(상대 고르기·입력칸·보내기)을 눌러도 귓속말은 안 끝난다.
static void test_whisper_click_idempotent()
{
	state st;
	down(st, 'T');
	assert(click(st, true) == action::to_korean);
	assert(click(st, true) == action::to_korean);
	assert(click(st, false) == action::none && st.whisper);
	assert(down(st, kVkReturn) == action::none && up(st, kVkReturn) == action::none);
	assert(down(st, 'T') == action::none); // 귓속말에 ㅅ 을 친 것 — 채팅을 새로 연 게 아니다
	assert(st.whisper);
}

// 메뉴를 닫으며(또는 이동 키를 길게 눌러) 걸린 영문 요청은 귓속말도 끝낸다. 그 뒤 Enter 는 예전 그대로.
static void test_whisper_cleared_by_requested_english()
{
	state st;
	down(st, 'T');
	click(st, true);
	assert(down(st, 'W', true, false, true) == action::to_english);
	assert(!st.whisper && !st.chat_open);
	down(st, 'T');
	down(st, kVkReturn);
	assert(up(st, kVkReturn) == action::to_english);
}

// 귓속말 창을 X 로 닫고 움직이면: 이동 키 하나를 0.3초 넘게 누른 순간 끝난 것으로 본다. 타자는 아니다.
static void test_whisper_move_hold()
{
	const bool none[kMoveKeys] = { false, false, false, false };
	const bool w[kMoveKeys] = { true, false, false, false };
	const bool s[kMoveKeys] = { false, false, true, false };
	const bool d[kMoveKeys] = { false, false, false, true };
	const bool sd[kMoveKeys] = { false, false, true, true };

	// 타자: W(ㅈ)를 0.1초씩 스무 번
	move_hold h;
	double t = 0.0;
	for (int i = 0; i < 20; ++i, t += 0.25)
	{
		assert(!moved_out_of_whisper(h, t, true, w));
		assert(!moved_out_of_whisper(h, t + 0.1, true, w));
		assert(!moved_out_of_whisper(h, t + 0.11, true, none));
	}
	// 겹쳐 치기: D 를 떼기 전에 S, S 를 떼기 전에 D … 누름이 1초 넘게 이어져 보여도 각 키는 0.2초다
	move_hold h2;
	t = 10.0;
	for (int i = 0; i < 5; ++i, t += 0.3)
	{
		assert(!moved_out_of_whisper(h2, t, true, d));
		assert(!moved_out_of_whisper(h2, t + 0.15, true, sd));
		assert(!moved_out_of_whisper(h2, t + 0.2, true, s));
		assert(!moved_out_of_whisper(h2, t + 0.29, true, sd));
	}
	// 무빙: W 를 누른 채 0.3초
	move_hold h3;
	assert(!moved_out_of_whisper(h3, 100.0, true, w));
	assert(!moved_out_of_whisper(h3, 100.25, true, w));
	assert(moved_out_of_whisper(h3, 100.31, true, w));
	// 귓속말 중이 아니면 아무 일도 없고, 귓속말이 시작된 순간부터 잰다
	move_hold h4;
	assert(!moved_out_of_whisper(h4, 0.0, false, w));
	assert(!moved_out_of_whisper(h4, 5.0, false, w));
	assert(!moved_out_of_whisper(h4, 5.1, true, w));
	assert(moved_out_of_whisper(h4, 5.45, true, w));
}

int main()
{
	test_whisper_keeps_korean_on_enter();
	test_whisper_click_needs_open_chat();
	test_whisper_click_idempotent();
	test_whisper_cleared_by_requested_english();
	test_whisper_move_hold();
	test_chat_cycle();
	test_fast_typing_after_t();
	test_enter_then_t_overlap();
	test_escape_closes();
	test_duplicate_events();
	test_key_repeat();
	test_korean_on_chat_off();
	test_disabled_and_blocking();
	test_requested_english();
	test_no_chat_key();
	test_reads_ime_only_rare_keys();
	test_second_chat_key();
	test_key_list_and_toggle();
	test_alt_shift();
	std::printf("sherbet_ime_test: 19 passed\n");
	return 0;
}
