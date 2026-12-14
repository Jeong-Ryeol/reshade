/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_ime.hpp 호스트 테스트 — 실제 플레이 순서(T → 한글로 채팅 → Enter → 무빙)대로 흘려 본다.
#include "sherbet_ime.hpp"
#include <cassert>
#include <cstdio>
#include <iterator>
#include <string>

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

// 창 스레드가 하는 그대로: Shift·Alt 를 누를 때 상대 키의 실제 상태로 먼저 맞추고 판단한다.
static action down_real(state &st, unsigned int vk, bool other_really_down)
{
	resync_modifier(st, vk, other_really_down);
	return down(st, vk);
}
// 쌍자음 하나(Shift 누름 → 글자 → Shift 뗌). Shift 를 뗄 때의 판단을 돌려준다. Alt 는 실제로 안 눌려 있다.
static action type_double_consonant(state &st)
{
	assert(down_real(st, kVkShift, false) == action::none);
	assert(down(st, 'E') == action::none && up(st, 'E') == action::none);
	return up(st, kVkShift);
}

// Alt+Tab 으로 나가면 Alt 를 뗀 것을 못 받는다. 돌아와서 채팅이 아닌 입력칸(휴대폰)에 쌍자음을 쳐도 영문으로 안 바꾼다
// (구매자 신고: '즉흥반띵' 이 '즉흥반ㄸLD' 로 — Shift 를 뗄 때마다 영문이 됐다).
static void test_alt_left_down_by_alt_tab()
{
	state st;
	assert(down_real(st, kVkMenu, false) == action::none); // Alt 누름 — 뗌은 다른 창이 가져간다
	st.chat_open = false; st.english_on_release = false;   // 게임으로 돌아옴(창 스레드가 지우는 것. Shift·Alt 는 안 지운다)
	assert(st.alt_down);
	assert(down(st, kVkHangul) == action::none && up(st, kVkHangul) == action::none);
	for (unsigned int vk : { 'W', 'M', 'R', 'G', 'M', 'D', 'Q', 'K', 'S' }) // 즉흥반
		assert(down(st, vk) == action::none && up(st, vk) == action::none);
	assert(type_double_consonant(st) == action::none);
	assert(!st.alt_down && !st.alt_shift);
	assert(type_double_consonant(st) == action::none);

	// 고치기 전 동작(맞추지 않으면): Shift 를 뗄 때마다 영문 — 이 테스트가 잡으려는 것
	state old;
	assert(down(old, kVkMenu) == action::none);
	assert(down(old, kVkShift) == action::none && up(old, kVkShift) == action::to_english);
	assert(down(old, kVkShift) == action::none && up(old, kVkShift) == action::to_english);
}

// 반대쪽: Shift 를 뗀 것을 못 받았다(Win+Shift+S 로 화면을 자르면 그 창이 가져간다). 그 뒤 Alt 만 눌러도(휴대폰 커서)
// Shift+Alt 로 보지 않는다.
static void test_shift_left_down_by_other_window()
{
	state st;
	assert(down_real(st, kVkShift, false) == action::none);
	assert(st.shift_down);
	assert(down_real(st, kVkMenu, false) == action::none);
	assert(!st.shift_down && !st.alt_shift);
	assert(up(st, kVkMenu) == action::none);
}

// 진짜 Shift+Alt 는 그대로 영문으로 돌린다. Shift 로 달리며(키 반복) Alt 를 짧게 눌렀다 뗀 직후의 Shift 반복은
// 'Alt 가 이미 떼어져 있다' 고 읽히지만, 반복에서는 맞추지 않으므로 Alt 를 뗀 메시지가 올 때 영문으로 바뀐다.
static void test_real_alt_shift_survives_resync()
{
	state st;
	assert(down_real(st, kVkShift, false) == action::none);
	assert(down_real(st, kVkMenu, true) == action::none);
	assert(st.alt_shift);
	assert(down_real(st, kVkShift, false) == action::none); // Shift 반복 — Alt 는 방금 뗐고 메시지는 아직 안 왔다
	assert(st.alt_down && st.alt_shift);
	assert(up(st, kVkMenu) == action::to_english);
	assert(up(st, kVkShift) == action::none);

	state rev; // 반대 순서(Alt 먼저)
	assert(down_real(rev, kVkMenu, false) == action::none);
	assert(down_real(rev, kVkShift, true) == action::none);
	assert(up(rev, kVkShift) == action::to_english);
	assert(up(rev, kVkMenu) == action::none);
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

// ── 채팅을 열기 전에 조합된 글자 · 게임 중인데 입력기가 한글이다 ──
// 입력기와 파이브엠 채팅 흉내. 순서와 성질은 시험판 기록(2026-12-11, 정렬 PC)에서 본 그대로다:
//  1) 입력기가 키를 먼저 본다 — 한글 상태에서 누른 글자 키는 먹고, 숫자 같은 키는 조합을 **그 자리에서 확정**한 뒤 통과시킨다.
//  2) 그다음 우리가 키를 판단한다.
//  3) 먹힌 글자 키는 그 **뒤에** 조합에 들어간다.
//  4) 먹힌 키를 판단하는 도중(2 와 3 사이)에 조합을 버리면 입력기가 망가진다 — 그 뒤로 글자 키를 먹기만 하고
//     글자를 내놓지 않는다. 프레임 신호에서 버리는 것은 괜찮다.
//  5) 다른 프로그램에서 한글로 두고 돌아오면 입력기는 한글인데 읽은 값은 영문이다. 읽은 값이 영문이면 영문 전환은
//     아무것도 안 한다 — 실제로 한 번 바꿔야 영문이 된다.
// 확정된 글자와 통과한 글자는 채팅 창이 떠 있을 때만 채팅칸에 들어간다(뜨기 전 것은 게임이 버린다).
// 조합은 자모를 이어 붙이기만 한다 — 검사하는 것은 '채팅칸에 무엇이 들어갔나' 와 '게임 중에 입력기가 영문인가' 다.
struct fake_game
{
	bool drop_in_key = false; // 참 = 처음 시험판(채팅 키를 판단하는 자리에서 조합을 버렸다)
	bool no_drop = false;     // 참 = 고치기 전(조합을 안 버린다)
	bool korean = false;      // 입력기가 실제로 한글 상태
	bool reads_korean = false; // 입력기 상태를 읽으면 나오는 값
	bool broken = false;      // 입력기가 망가졌다(4)
	bool cursor = false;      // 마우스 커서가 보인다(휴대폰·메뉴 같은 창)
	bool chat_focus = false;  // 채팅 창이 떴다
	bool in_key = false;      // 먹힌 키를 판단하는 중
	double now = 0.0;
	int forced = 0;           // 영문으로 되돌린 횟수
	std::wstring composing;   // 입력기 안에서 조합 중인 글자
	std::wstring chat;        // 채팅칸에 들어간 글자
	state st;
	stale sl;
	stuck sk;

	void commit()
	{
		if (chat_focus)
			chat += composing;
		composing.clear();
	}
	void drop()
	{
		if (no_drop || composing.empty())
			return;
		composing.clear();
		if (in_key)
			broken = true;
	}
	// 입력기를 바꾼다 — 읽은 값이 이미 그 값이면 아무 일도 없다(5).
	void set_mode(bool want_korean)
	{
		if (reads_korean == want_korean)
			return;
		reads_korean = korean = want_korean;
		if (!korean && !composing.empty())
			commit(); // 영문으로 바뀌면 조합은 확정된다
	}
	// 다른 프로그램에서 한글로 두고 돌아왔다(5).
	void come_back_in_korean()
	{
		korean = true;
		reads_korean = false;
		stuck_reset(sk);
		set_mode(false); // 돌아오면 영문 요청 — 읽은 값이 영문이라 아무 일도 없다
	}
	// jamo = 그 키의 한글 자모(없으면 0), ascii = 영문 상태에서 들어가는 글자(없으면 0)
	void key_down(unsigned int vk, wchar_t jamo, wchar_t ascii)
	{
		const bool eaten = korean && jamo != 0;
		if (!eaten && !composing.empty() && vk != kVkShift) // Shift 만 누르는 것은 조합을 확정하지 않는다(쌍자음)
			commit();
		const bool was_open = st.chat_open;
		const bool closing_key_held = st.english_on_release;
		const action act = on_key_down(st, true, true, 'T', vk, false, false);
		in_key = eaten;
		stale_on_key(sl, was_open, st.chat_open, !was_open && st.chat_open && stale_in_game(!cursor, closing_key_held, sk.manual), vk, false);
		if (drop_in_key && !was_open && st.chat_open)
			drop();
		if (act != action::none)
			stuck_reset(sk);
		else if (!was_open && !st.chat_open)
			stuck_on_key_down(sk, vk, eaten, eaten && !cursor, now);
		if (act == action::to_korean)
			set_mode(true);
		else if (act == action::to_english)
			set_mode(false);
		in_key = false;
		if (eaten && !broken)
			composing += jamo;
		else if (!eaten && chat_focus && ascii != 0)
			chat += ascii;
	}
	void key_up(unsigned int vk)
	{
		const bool was_open = st.chat_open;
		const action act = on_key_up(st, true, vk, false);
		stale_on_key(sl, was_open, st.chat_open, false, vk, true);
		if (act != action::none)
			stuck_reset(sk);
		if (act == action::to_english)
			set_mode(false);
	}
	void frame()
	{
		now += 1.0 / 60.0;
		if (stale_on_tick(sl))
			drop();
		if (stuck_on_tick(sk, !st.chat_open, now))
		{
			// 읽은 값을 믿지 않고 한글→영문으로 실제로 한 번 바꾼다. 조합 중인 글자는 버린다.
			composing.clear();
			reads_korean = true;
			set_mode(false);
			++forced;
		}
	}
	void tap(unsigned int vk, wchar_t jamo, wchar_t ascii)
	{
		key_down(vk, jamo, ascii);
		frame();
		key_up(vk);
		frame();
	}
	// 채팅칸에 '안' 을 친다(ㅇㅏㄴ) — 조합 중인 것까지 합쳐 채팅칸에 보이는 글자를 돌려준다.
	std::wstring type_an()
	{
		tap('D', L'ㅇ', 'd');
		tap('K', L'ㅏ', 'k');
		tap('S', L'ㄴ', 's');
		return chat + composing;
	}
};

// 정렬 신고: 게임 중에 입력기가 한글인 채로 ㅇㅓ 를 누르고 T 로 채팅을 열면, 빈칸이다가 '1' 을 누를 때 '엇1' 이 됐다.
static void test_stale_typed_before_chat_is_dropped()
{
	for (const bool fixed : { false, true })
	{
		fake_game g;
		g.no_drop = !fixed;
		g.korean = g.reads_korean = true;
		g.sk.tries = kStuckTries;   // 이 시험은 조합 버리기만 본다 — 영문 되돌리기는 포기한 뒤로 둔다
		g.tap('D', L'ㅇ', 'd');
		g.tap('J', L'ㅓ', 'j');
		g.key_down('T', L'ㅅ', 't'); // 채팅을 연다 — T 도 입력기에 먹힌다
		g.frame();
		g.key_up('T');
		g.frame();
		g.chat_focus = true;
		assert(g.chat.empty());      // 채팅칸은 비어 있다
		g.tap('1', 0, '1');
		if (fixed)
			assert(g.chat == L"1");
		else
			assert(g.chat == L"ㅇㅓㅅ1"); // 고치기 전: 열기 전에 친 것이 딸려 들어간다(이 흉내가 그 증상을 낸다는 확인)
	}
}

// 정렬 신고(처음 시험판): 게임 중에 막 누르다가 T 를 누르면 채팅에 한글이 안 쳐지고 스페이스만 쳐졌다.
// 채팅 키를 판단하는 자리에서 조합을 버린 탓 — 지금은 프레임 신호에서만 버린다.
static void test_stale_typing_works_after_mashing_keys()
{
	for (const bool first_trial : { true, false })
	{
		fake_game g;
		g.drop_in_key = first_trial;
		g.korean = g.reads_korean = true;
		g.sk.tries = kStuckTries;
		g.tap('W', L'ㅈ', 'w');
		g.tap('A', L'ㅁ', 'a');
		g.tap('D', L'ㅇ', 'd');
		g.tap('T', L'ㅅ', 't');
		g.chat_focus = true;
		const std::wstring shown = g.type_an();
		g.tap(' ', 0, ' ');
		if (first_trial)
			assert(g.chat == L" ");  // 처음 시험판: 한글은 안 쳐지고 스페이스만 쳐진다(이 흉내가 그 증상을 낸다는 확인)
		else
			assert(shown == L"ㅇㅏㄴ" && g.chat == L"ㅇㅏㄴ ");
	}
}

// 시험판 기록의 다른 한 건: Enter 를 떼기 전에 T 를 다시 누르면(연타) 한글인 채라 T 가 'ㅅ' 으로 조합됐다.
static void test_stale_enter_then_t_overlap()
{
	fake_game g;
	g.tap('T', 0, 't');
	g.chat_focus = true;
	assert(g.korean);
	g.cursor = true;                 // 채팅 창에는 커서가 보인다
	g.key_down(kVkReturn, 0, 0);
	g.chat_focus = false;            // 채팅이 닫혔다 — 커서는 아직 안 사라졌다
	g.key_down('T', L'ㅅ', 't');     // Enter 를 떼기 전
	g.key_up(kVkReturn);
	g.frame();
	g.key_up('T');
	g.frame();
	g.chat_focus = true;
	g.tap('1', 0, '1');
	assert(g.chat == L"1");
	assert(g.korean);                // 새 채팅은 한글 그대로다
}

// 채팅 키를 누르고 있으면 반복되는 T 도 계속 조합에 들어온다 — 뗄 때까지 버린다. 그사이 이동 키를 떼도 끝나지 않는다.
static void test_stale_held_chat_key_and_released_move_key()
{
	fake_game g;
	g.korean = g.reads_korean = true;
	g.sk.tries = kStuckTries;
	g.key_down('W', L'ㅈ', 'w');     // 달리는 중
	g.key_down('T', L'ㅅ', 't');
	g.frame();
	g.key_up('W');
	g.key_down('T', L'ㅅ', 't');     // 누르고 있어 반복
	g.frame();
	g.key_down('T', L'ㅅ', 't');
	g.key_up('T');                   // 마지막 반복 뒤 프레임이 오기 전에 뗐다 — 뗀 뒤 한 번 더 버린다
	g.frame();
	g.chat_focus = true;
	g.tap('1', 0, '1');
	assert(g.chat == L"1");
	assert(!stale_running(g.sl));
}

// 채팅을 연 뒤에 친 글자는 건드리지 않는다. T 를 떼기 전에 다음 글자를 누르는 빠른 입력도, T 를 떼자마자 치는 글자도.
static void test_stale_keeps_what_is_typed_after_opening()
{
	fake_game slow;
	slow.tap('T', 0, 't');           // 평소: 게임 중엔 영문이라 T 는 먹히지 않는다
	slow.chat_focus = true;
	assert(slow.type_an() == L"ㅇㅏㄴ");
	for (int i = 0; i < 100; ++i)
		slow.frame();
	slow.tap('1', 0, '1');
	assert(slow.chat == L"ㅇㅏㄴ1");

	fake_game fast;
	fast.key_down('T', 0, 't');
	fast.key_down('D', L'ㅇ', 'd');  // T 를 떼기 전
	fast.frame();
	fast.key_up('T');
	fast.frame();
	fast.key_up('D');
	fast.chat_focus = true;
	fast.tap('K', L'ㅏ', 'k');
	assert(fast.composing == L"ㅇㅏ");

	fake_game quick;
	quick.key_down('T', 0, 't');
	quick.frame();
	quick.key_up('T');
	quick.key_down('D', L'ㅇ', 'd'); // T 를 뗀 뒤 프레임이 오기 전에 눌렀다
	quick.frame();
	quick.key_up('D');
	quick.frame();
	assert(quick.composing == L"ㅇ");
}

// 커서가 보이는 창(휴대폰·메뉴)의 입력칸에서 한글을 치다가 누른 ㅅ(T) — 채팅 열기로 보이지만 치던 글자를 지우지 않는다.
static void test_stale_not_while_cursor_is_showing()
{
	fake_game g;
	g.korean = g.reads_korean = true; // 사용자가 한/영 키로 직접 바꿨다
	g.cursor = true;
	g.chat_focus = true;             // 그 창의 입력칸
	g.tap('A', L'ㅁ', 'a');
	g.tap('K', L'ㅏ', 'k');
	g.tap('T', L'ㅅ', 't');
	for (int i = 0; i < 10; ++i)
		g.frame();
	assert(g.composing == L"ㅁㅏㅅ");
	assert(g.forced == 0);
}

// 구매자 신고(2026-12-14): 커서 없이 치는 입력칸(휴대폰 호출 사유)에서 한/영을 누르고 '있어요' 를 치면 '있' 이 사라졌다 —
// 닫힌 뒤 처음 누른 ㅆ(Shift+T)을 채팅 열기로 보고 치던 글자를 버렸다. Enter 로 보내고 다시 쳐도 마찬가지였다.
static void test_stale_keeps_typing_after_manual_korean()
{
	assert(stale_in_game(true, false, false) && stale_in_game(false, true, false) && !stale_in_game(false, false, false));
	assert(!stale_in_game(true, false, true) && !stale_in_game(false, true, true));

	fake_game g;
	g.chat_focus = true;                 // 휴대폰 입력칸 — 커서는 안 보인다
	for (int round = 0; round < 2; ++round)
	{
		g.tap(kVkHangul, 0, 0);          // 한/영을 눌러 한글로
		g.korean = g.reads_korean = true;
		assert(g.sk.manual);
		g.tap('D', L'ㅇ', 'd');
		g.tap('L', L'ㅣ', 'l');
		g.key_down(kVkShift, 0, 0);
		g.key_down('T', L'ㅆ', 'T');
		for (int i = 0; i < 10; ++i)
			g.frame();                   // 누르고 있는 동안
		g.key_up('T');
		g.frame();
		g.key_up(kVkShift);
		g.frame();
		g.tap('D', L'ㅇ', 'd');
		g.tap('J', L'ㅓ', 'j');
		assert(g.composing == L"ㅇㅣㅆㅇㅓ");
		assert(g.forced == 0 && !stale_running(g.sl));
		g.key_down(kVkReturn, 0, 0);     // 보냈다
		g.key_up(kVkReturn);
		assert(!g.korean);               // 영문으로 돌아간다 — 다음엔 다시 한/영을 누르고 친다
	}
	assert(g.chat == L"ㅇㅣㅆㅇㅓㅇㅣㅆㅇㅓ");
}

// 대가: 게임 중에 한/영을 직접 누르고 이동하다 T 로 채팅을 열면 그 한 번은 열기 전 글자가 딸려 들어간다.
// 채팅을 열면 '직접 눌렀다' 는 지워진다 — 그 뒤에 또 한글로 남으면 다시 평소대로 버린다.
static void test_stale_manual_korean_in_game_is_one_time()
{
	fake_game g;
	g.tap(kVkHangul, 0, 0);
	g.korean = g.reads_korean = true;
	g.tap('D', L'ㅇ', 'd');
	g.tap('J', L'ㅓ', 'j');
	g.tap('T', L'ㅅ', 't');
	g.chat_focus = true;
	g.tap('1', 0, '1');
	assert(g.chat == L"ㅇㅓㅅ1");
	assert(!g.sk.manual);
	g.key_down(kVkReturn, 0, 0);
	g.chat_focus = false;
	g.key_up(kVkReturn);
	assert(!g.korean);
	g.chat.clear();

	g.korean = g.reads_korean = true;    // 다시 한글로 남았다(되돌리기를 포기한 PC)
	g.sk.tries = kStuckTries;
	g.tap('D', L'ㅇ', 'd');
	g.tap('J', L'ㅓ', 'j');
	g.tap('T', L'ㅅ', 't');
	g.chat_focus = true;
	g.tap('1', 0, '1');
	assert(g.chat == L"1");
}

// 같은 키가 두 번 와도(raw input + WM_KEYDOWN) 결과가 같고, 채팅을 닫으면 끝난다.
static void test_stale_duplicate_events_and_close()
{
	stale s;
	stale_on_key(s, false, true, true, 'T', false);
	assert(s.opener == 'T' && !s.released);
	stale_on_key(s, true, true, false, 'T', false);  // 두 번째 T 누름
	assert(s.opener == 'T' && !s.released);
	assert(stale_on_tick(s) && stale_running(s));
	stale_on_key(s, true, true, false, 'T', true);   // 뗐다
	stale_on_key(s, true, true, false, 'T', true);   // 두 번째 T 뗌
	assert(stale_running(s) && s.released);
	assert(stale_on_tick(s) && !stale_running(s));   // 마지막으로 한 번 버리고 끝
	assert(!stale_on_tick(s));
	stale_on_key(s, true, true, false, 'T', false);  // 채팅 중에 치는 ㅅ
	assert(!stale_running(s));
	stale s2;
	stale_on_key(s2, false, true, true, 'T', false);
	stale_on_key(s2, true, false, false, kVkEscape, false); // 바로 닫았다
	assert(!stale_running(s2) && !stale_on_tick(s2));
	stale s3;
	stale_on_key(s3, false, true, false, 'T', false);       // 커서가 보일 때 열었다
	assert(!stale_running(s3));
	stale_on_key(s3, false, false, false, 'W', false);      // 게임 중 이동 키
	assert(!stale_running(s3));
}

// 정렬 PC 기록: 다른 프로그램에서 한글로 두고 돌아오면 게임 중인데 이동 키가 계속 입력기에 먹혔다(읽은 값은 영문).
// 이동 키 하나가 먹히면 다음 프레임에 영문으로 되돌린다 — 그 뒤 키는 안 먹히고, T 로 연 채팅은 비어 있다.
static void test_stuck_korean_in_game_is_forced_back()
{
	fake_game g;
	g.come_back_in_korean();
	assert(g.korean);                // 돌아올 때의 영문 요청은 아무 일도 못 했다
	g.tap('W', L'ㅈ', 'w');
	assert(!g.korean && g.forced == 1);
	g.tap('A', L'ㅁ', 'a');
	g.tap('D', L'ㅇ', 'd');
	assert(g.composing.empty() && g.forced == 1);
	g.tap('T', L'ㅅ', 't');
	g.chat_focus = true;
	assert(g.korean);                // 채팅은 한글
	assert(g.type_an() == L"ㅇㅏㄴ");
	g.tap('1', 0, '1');
	assert(g.chat == L"ㅇㅏㄴ1");
}

// 되돌리기를 걸어 둔 사이(다음 프레임 전)에 채팅을 열었으면 되돌리지 않는다 — 채팅은 한글이어야 한다.
static void test_stuck_not_after_chat_opens()
{
	fake_game g;
	g.come_back_in_korean();
	g.key_down('W', L'ㅈ', 'w');
	assert(g.sk.pending);
	g.key_down('T', L'ㅅ', 't');     // 프레임이 오기 전에 채팅을 열었다
	g.frame();
	g.key_up('W');
	g.key_up('T');
	g.frame();
	g.chat_focus = true;
	assert(g.forced == 0 && g.korean);
	g.tap('1', 0, '1');
	assert(g.chat == L"1");          // 열기 전에 눌린 ㅈ·ㅅ 은 버려졌다
}

// 한/영 키를 직접 눌러 한글로 바꾼 것, 커서가 보이는 창에서 치는 것은 되돌리지 않는다.
static void test_stuck_respects_manual_toggle_and_cursor()
{
	fake_game manual;
	manual.key_down(kVkHangul, 0, 0); // 사용자가 한/영을 눌렀다
	manual.korean = manual.reads_korean = true;
	manual.key_up(kVkHangul);
	manual.tap('W', L'ㅈ', 'w');
	manual.tap('A', L'ㅁ', 'a');
	assert(manual.korean && manual.forced == 0);

	fake_game phone;
	phone.come_back_in_korean();
	phone.cursor = true;
	phone.tap('W', L'ㅈ', 'w');
	phone.tap('A', L'ㅁ', 'a');
	assert(phone.korean && phone.forced == 0);

	stuck s;                          // 글자 키가 아닌 것, 안 먹힌 것은 증거가 아니다
	stuck_on_key_down(s, kVkShift, true, true, 0.0);
	stuck_on_key_down(s, 'W', false, true, 0.0);
	assert(!s.pending);
}

// 되돌리기가 안 먹는 PC 에서 이동 키마다 입력기를 건드리지 않는다 — 1초에 한 번, 3번까지만.
// 입력기를 우리가 바꾸면(채팅 닫기 등) 처음부터 다시 센다.
static void test_stuck_gives_up_after_a_few_tries()
{
	stuck s;
	double now = 10.0;
	int forced = 0;
	for (int i = 0; i < 600; ++i, now += 1.0 / 60.0) // 10초 동안 프레임마다 이동 키가 먹힌다
	{
		stuck_on_key_down(s, 'W', true, true, now);
		stuck_on_key_down(s, 'W', true, true, now); // 같은 키가 두 번 와도 같다
		if (stuck_on_tick(s, true, now))
		{
			++forced;
			assert(!stuck_on_tick(s, true, now));
		}
	}
	assert(forced == kStuckTries);
	stuck_reset(s);
	stuck_on_key_down(s, 'W', true, true, now);
	assert(stuck_on_tick(s, true, now));
}

int main()
{
	test_stale_typed_before_chat_is_dropped();
	test_stale_typing_works_after_mashing_keys();
	test_stale_enter_then_t_overlap();
	test_stale_held_chat_key_and_released_move_key();
	test_stale_keeps_what_is_typed_after_opening();
	test_stale_not_while_cursor_is_showing();
	test_stale_keeps_typing_after_manual_korean();
	test_stale_manual_korean_in_game_is_one_time();
	test_stale_duplicate_events_and_close();
	test_stuck_korean_in_game_is_forced_back();
	test_stuck_not_after_chat_opens();
	test_stuck_respects_manual_toggle_and_cursor();
	test_stuck_gives_up_after_a_few_tries();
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
	test_alt_left_down_by_alt_tab();
	test_shift_left_down_by_other_window();
	test_real_alt_shift_survives_resync();
	std::printf("sherbet_ime_test: 35 passed\n");
	return 0;
}
