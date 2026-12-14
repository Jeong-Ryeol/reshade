/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// Sherbet 한글 키밀림 방지 — 순수 로직(플랫폼 비의존).
// tools/sherbet_ime_test.cpp 가 이 헤더를 그대로 컴파일해 검증한다.
//
// 증상: 입력기가 한글 상태면 W/A/S/D 가 ㅈ/ㅁ/ㄴ/ㅇ 조합을 거쳐 게임에 들어가 무빙이 밀린다.
//       영문 상태면 멀쩡하다(구매자 실측). FiveM 은 채팅 한글 때문에 게임 창의 입력기를 켜 둔다.
// 대응: 평소엔 영문, 채팅 키(보통 T)를 누르면 한글, Enter·Esc 로 채팅을 끝내면 다시 영문.
//       한글을 아예 막으면 채팅에서 한글을 못 친다 — 그래서 막지 않고 **때맞춰 바꾼다.**
//
// ⚠️ 채팅 키는 **누를 때** 한글로 바꾼다. 뗄 때 바꾸면 T 를 떼기 전에 다음 글자를 누르는
//    빠른 입력(래피드 트리거)에서 첫 글자가 영문으로 들어간다.
// ⚠️ Enter·Esc 는 **누를 때 표시만 하고 뗄 때** 영문으로 바꾼다. 누르는 순간 바꾸면 Enter 로
//    확정되는 마지막 글자 조합과 겹칠 수 있다. 그 사이 채팅 키를 다시 누르면(Enter→T 연타)
//    영문 전환을 취소해 새 채팅이 한글로 남는다.
// ⚠️ 같은 키 이벤트가 두 번 올 수 있다(raw input 과 WM_KEY* 를 둘 다 받는 게임). 모든 판단은
//    **두 번 불러도 결과가 같게** 짠다.
// ⚠️ 셰르벳 메뉴가 키보드를 잡고 있을 땐(우리 입력칸에 한글을 치는 중) 아무것도 안 한다.
// ⚠️ 입력기 API 는 reads_ime() 키에서만 부른다. 무빙 키마다 부르면 그 호출이 게임 메시지 처리를
//    붙잡아 오히려 빠른 입력이 영향을 받는다.
#pragma once

namespace sherbet
{
	namespace ime
	{
		enum class action
		{
			none,
			to_english,
			to_korean,
		};

		constexpr unsigned int kVkReturn = 0x0D;
		constexpr unsigned int kVkEscape = 0x1B;
		constexpr unsigned int kVkHangul = 0x15; // 한/영
		constexpr unsigned int kVkMenu = 0x12;   // Alt — 오른쪽 Alt 를 한/영으로 쓰는 키보드
		constexpr unsigned int kVkRMenu = 0xA5;
		constexpr unsigned int kVkShift = 0x10;
		constexpr unsigned int kDefaultChatKey = 'T';
		constexpr unsigned int kDefaultChatKey2 = 0x76; // F7 — 서버에 따라 다른 채팅(무전 등)을 여는 두 번째 키

		// 채팅(글 입력) 창을 여는 키 목록. 설정 카드의 [+ 키 추가] 로 늘린다. 0 = 빈칸.
		// 기본 = T(채팅) · F7(무전 등) · F9(이모트) · F10(치장) — 정렬 서버에서 글을 치는 창들.
		constexpr int kMaxChatKeys = 8;
		struct chat_keys
		{
			unsigned int k[kMaxChatKeys] = {};
		};
		inline chat_keys default_chat_keys() { chat_keys c; c.k[0] = 'T'; c.k[1] = 0x76; c.k[2] = 0x78; c.k[3] = 0x79; return c; }

		struct state
		{
			bool chat_open = false;          // 채팅 키로 채팅이 열렸다고 보는 중(Enter·Esc 로 닫힌다)
			bool english_on_release = false; // Enter·Esc 를 눌렀다 — 떼면 영문으로
			bool shift_down = false;
			bool alt_down = false;
			bool alt_shift = false;          // Shift+Alt 를 같이 눌렀다 — 떼면 영문으로
			bool whisper = false;            // 귓속말 창에서 치는 중 — Enter 로 보내도 창이 안 닫히니 한글 그대로
		};

		// ── 귓속말 ───────────────────────────────────────────────────────────
		// 귓속말 창은 채팅을 연 뒤 **마우스로** 여는 창이고, Enter 로 보내도 닫히지 않는다. 그래서 Enter 를
		// 채팅 끝으로 보면 두 번째 귓속말부터 영문으로 쳐진다(구매자 신고).
		// 리쉐이드는 게임 화면을 못 읽는다 — 사용자가 귓속말 버튼 자리를 한 번 정해 두고, 그 자리를 누르면
		// 귓속말이 시작된 것으로 본다. 끝은 Esc, 또는 이동 키를 길게 누르는 것(아래 moved_out_of_whisper).
		//
		// ⚠️ 클릭은 **채팅이 열려 있을 때만** 센다. 게임 중 사격 클릭이 우연히 그 자리에 걸려 한글이 되면
		//    무빙이 밀린다 — 이 기능이 막으려는 바로 그 증상이다.
		inline action on_click(state &st, bool enabled, bool korean_on_chat, bool in_whisper_area, bool overlay_blocking)
		{
			if (!enabled || overlay_blocking || !in_whisper_area || !st.chat_open)
				return action::none;
			st.whisper = true;
			return korean_on_chat ? action::to_korean : action::none;
		}

		// 귓속말 창을 마우스(X 버튼)로 닫으면 Esc 도 Enter 도 오지 않는다. 그대로 두면 한글인 채 게임으로
		// 돌아가 무빙이 밀린다. **이동 키 하나를 kMoveHoldSeconds 넘게 누르고 있으면** 타자가 아니라 무빙이다
		// (타자는 한 글자에 0.1초 안팎) → 귓속말이 끝난 것으로 보고 영문으로 돌린다.
		// 키마다 따로 잰다 — 'ㅇㄴㅇ' 처럼 이동 키 자리 글자를 이어 치면 누름이 겹쳐 하나로 보이기 때문이다.
		constexpr double kMoveHoldSeconds = 0.3;
		constexpr int kMoveKeys = 4;
		struct move_hold
		{
			double since[kMoveKeys] = { -1.0, -1.0, -1.0, -1.0 }; // 그 키를 누르기 시작한 시각. 음수 = 안 누르는 중
		};
		// 시각은 호출자가 넣는다(단조 시계, 초). down[i] = i 번째 이동 키가 지금 눌려 있는가.
		inline bool moved_out_of_whisper(move_hold &h, double now, bool whisper, const bool down[kMoveKeys])
		{
			bool moved = false;
			for (int i = 0; i < kMoveKeys; ++i)
			{
				if (!whisper || !down[i])
				{
					h.since[i] = -1.0;
					continue;
				}
				if (h.since[i] < 0.0)
					h.since[i] = now;
				if (now - h.since[i] >= kMoveHoldSeconds)
					moved = true;
			}
			return moved;
		}

		// ── 채팅을 열기 전에 조합된 글자 ─────────────────────────────────────
		// 게임 중에 입력기가 한글인 순간이 있다(Enter 를 떼기 전에 다시 T 를 누르는 연타, 아래 stuck 의 경우).
		// 그때 누른 이동 키와 채팅 키(T=ㅅ)는 입력기 안에서 조합된다. 파이브엠은 채팅 창이 뜨기 전에 온 조합을 채팅에
		// 넘기지 않지만 조합은 입력기에 남아 있어서, 채팅을 열고 처음 누르는 키에 딸려 들어간다 — 게임 중에 ㅇㅓ 를
		// 누르고 T 로 채팅을 열면 빈칸이다가 '1' 을 누를 때 '엇1' 이 된다(정렬 신고. 시험판 기록에서 확인: T 가
		// 입력기에 먹힌 채 열린 채팅에서 'ㅅ' 이 조합 중이었다).
		// 대응: 채팅을 **게임 중에** 열면, 채팅 키를 뗄 때(또는 다른 키를 누를 때)까지 프레임 신호마다 입력기 조합을
		// 버린다. 그 뒤에 치는 글자부터가 채팅이다.
		// ⚠️ 조합은 **키 메시지 밖에서만**(렌더 스레드가 프레임마다 보내는 신호를 처리할 때) 버린다. 입력기가 먹은 키를
		//    우리가 판단하는 그 자리에서 버리면 입력기가 망가진다 — 그 뒤로 한글 키를 먹기만 하고 글자를 내놓지 않아
		//    채팅에 한글이 안 쳐지고 스페이스만 쳐졌다(정렬 실측 2026-12-11. 다른 창에 갔다 와야 풀렸다).
		//    그래서 stale_on_key 는 상태만 바꾸고, 버리라는 답은 stale_on_tick 만 한다.
		// ⚠️ 게임 중에 열 때만 한다(stale_in_game). 커서가 보이는 창(휴대폰·메뉴)의 입력칸에서 한글을 치다가 누른
		//    ㅅ(T)을 채팅 열기로 잘못 보면 치던 글자를 지워 버린다.
		//    - 마우스 커서가 숨겨져 있다 = 게임 중이다.
		//    - Enter·Esc 를 아직 안 뗐다 = 방금 채팅을 닫고 바로 다시 여는 연타다. 닫힌 채팅의 커서가 아직 보일 수 있어 따로 본다.
		//    - 한/영 키를 직접 눌러 둔 뒤다(manual = 아래 stuck 의 manual) = 게임 중이 아니라 어딘가에 글을 치는 중이다.
		//      **커서 없이 치는 입력칸**이 있다 — 휴대폰 호출 사유 칸에서 한/영을 누르고 '있어요' 를 치면 ㅆ(Shift+T)에서
		//      '있' 이 통째로 사라졌고, Enter 로 보낸 뒤 다시 쳐도 마찬가지였다(구매자 신고 2026-12-14).
		//      우리가 입력기를 바꾸면(채팅 열기·닫기) manual 은 지워지므로 그 뒤 채팅은 평소대로 버린다.
		//      대가: 게임 중에 한/영을 직접 누르고 이동하다 T 로 채팅을 열면 그 한 번은 열기 전 글자가 딸려 들어간다.
		inline bool stale_in_game(bool cursor_hidden, bool closing_key_held, bool manual) { return !manual && (cursor_hidden || closing_key_held); }
		struct stale
		{
			unsigned int opener = 0; // 채팅을 연 키. 0 = 안 하는 중
			bool released = false;   // 그 키를 뗐다 — 다음 프레임 신호에서 한 번 더 버리고 끝낸다
		};
		inline bool stale_running(const stale &s) { return s.opener != 0; }
		// 키 이벤트마다 부른다(was_open·open = 그 키를 판단하기 전·후의 chat_open, gameplay = stale_in_game).
		// 같은 키가 두 번 와도(raw input + WM_KEYDOWN) 결과가 같다.
		inline void stale_on_key(stale &s, bool was_open, bool open, bool gameplay, unsigned int vk, bool key_up)
		{
			if (!was_open && open)
			{
				s.opener = gameplay ? vk : 0;
				s.released = false;
				return;
			}
			if (s.opener == 0)
				return;
			if (!open)
			{
				s = stale();
				return;
			}
			if (key_up)
			{
				if (vk == s.opener)
					s.released = true;
				return; // 다른 키(달리던 이동 키)를 뗀 것은 상관없다
			}
			if (vk == s.opener && !s.released)
				return;  // 채팅 키를 누르고 있어 반복된다 — 아직 채팅을 여는 중이다
			s = stale(); // 다른 키를 눌렀다 — 여기부터는 채팅에 치는 글자다. 더는 버리지 않는다
		}
		// 프레임 신호마다 부른다. 참이면 호출자가 입력기 조합을 버린다.
		inline bool stale_on_tick(stale &s)
		{
			if (s.opener == 0)
				return false;
			if (s.released)
				s = stale();
			return true;
		}

		// ── 게임 중인데 입력기가 한글이다 ─────────────────────────────────────
		// 다른 프로그램에서 한글을 치다 게임으로 돌아오면 입력기는 한글인데, 게임 창의 입력기 상태는 '영문' 이라고 읽힌다
		// (정렬 PC 시험판 기록 2026-12-11: 돌아온 뒤 4분 동안 이동 키가 전부 입력기에 먹혔고, 그사이 읽은 값은 계속 영문).
		// 읽은 값이 영문이면 영문 전환은 '이미 영문' 이라 아무것도 안 하므로 그대로 한글로 남는다.
		// 그래서 읽은 값 대신 **증거**를 본다: 게임 중에 누른 글자 키를 입력기가 먹었으면(VK_PROCESSKEY) 한글이다.
		// 그러면 다음 프레임 신호에서 영문으로 되돌린다(호출자가 읽은 값을 믿지 않고 실제로 한 번 바꾼다).
		// ⚠️ 게임 중일 때만: 채팅이 닫혀 있고, 커서가 숨겨져 있고(커서가 보이는 창의 입력칸은 손대지 않는다),
		//    한/영 키를 직접 누른 적이 없을 때(일부러 바꾼 것은 되돌리지 않는다).
		// ⚠️ 되돌리기가 안 먹는데 매번 다시 하면 이동 키마다 입력기를 건드리게 된다 — kStuckEverySeconds 에 한 번,
		//    kStuckTries 번까지만. 입력기를 우리가 바꾸면(채팅 열기·닫기·게임으로 돌아옴) 처음부터 다시 센다(stuck_reset).
		constexpr int kStuckTries = 3;
		constexpr double kStuckEverySeconds = 1.0;
		struct stuck
		{
			bool manual = false;  // 한/영 키를 직접 눌렀다
			bool pending = false; // 다음 프레임 신호에서 되돌린다
			int tries = 0;
			double next = 0.0;    // 이 시각 전에는 다시 걸지 않는다
		};
		inline void stuck_reset(stuck &s) { s = stuck(); }
		// 채팅이 닫혀 있고 메뉴가 키보드를 안 잡았을 때 **누른** 키마다 부른다. eaten = 입력기가 그 키를 먹었다.
		// 시각은 호출자가 넣는다(단조 시계, 초). 같은 키가 두 번 와도 결과가 같다.
		inline void stuck_on_key_down(stuck &s, unsigned int vk, bool eaten, bool cursor_hidden, double now)
		{
			if (vk == kVkHangul)
			{
				s.manual = true;
				s.pending = false;
				return;
			}
			if (eaten && vk >= 'A' && vk <= 'Z' && cursor_hidden && !s.manual && s.tries < kStuckTries && now >= s.next)
				s.pending = true;
		}
		// 프레임 신호마다 부른다. 참이면 호출자가 입력기를 영문으로 되돌린다.
		// in_game = 지금도 채팅이 닫혀 있고 메뉴가 키보드를 안 잡았다(걸어 둔 사이 채팅을 열었으면 안 한다).
		inline bool stuck_on_tick(stuck &s, bool in_game, double now)
		{
			if (!s.pending)
				return false;
			s.pending = false;
			if (!in_game)
				return false;
			++s.tries;
			s.next = now + kStuckEverySeconds;
			return true;
		}

		// Shift·Alt 상태를 따라간다. 막혀 있어도(메뉴) 따라가야 떼기를 놓쳐 눌린 채 남지 않는다.
		// ⚠️ Shift+Alt 는 윈도우 기본 자판 전환 단축키(왼쪽 Alt+Shift)다. 영어 자판을 같이 깔아 둔 사람은
		//    파이브엠에서 Shift+Alt(1인칭 전환 등)를 누를 때 한국어 자판으로 넘어가 한글이 된다(구매자 신고).
		//    한글만 깔린 사람도 다른 창에서 한글로 두고 돌아오면 그 상태가 보일 수 있다 — 채팅 밖이면 영문으로 돌린다.
		inline void track_modifier(state &st, unsigned int vk, bool down)
		{
			if (vk == kVkShift)
				st.shift_down = down;
			else if (vk == kVkMenu)
				st.alt_down = down;
			else
				return;
			if (down && st.shift_down && st.alt_down)
				st.alt_shift = true;
		}

		// Shift·Alt 를 **누를 때** on_key_down 앞에서 부른다. other_down = 상대 키(Shift 면 Alt, Alt 면 Shift)가 지금
		// 실제로 눌려 있는가 — 호출자가 키보드에서 직접 읽어 준다.
		// 다른 창에 가 있는 동안 뗀 키는 게임 창이 못 받는다. Alt+Tab 으로 나가면 Alt 가 눌린 채로 남아서, 돌아온 뒤
		// Shift 를 누를 때마다 Shift+Alt 로 보고 뗄 때 영문으로 바꿨다 — 채팅이 아닌 입력칸(휴대폰)에서 쌍자음을 치면
		// 그 글자 뒤로 영문이 됐다(구매자 신고 2026-12-13: '즉흥반띵' → '즉흥반ㄸLD'. 게임 안에서 Alt 를 한 번 누르면
		// 풀려서 될 때도 있고 안 될 때도 있었다).
		// ⚠️ **새로 누를 때만** 맞춘다(우리가 그 키를 안 눌린 것으로 알고 있을 때). 누르고 있어 반복되는 동안에도 맞추면,
		//    Shift 로 달리며 Alt 를 짧게 눌렀다 뗀 직후의 Shift 반복이 '방금 뗀 Alt' 를 먼저 지워 버려 영문 전환을 놓친다
		//    (읽는 값은 지금의 키보드고, 뗐다는 메시지는 아직 줄 서 있다).
		inline void resync_modifier(state &st, unsigned int vk, bool other_down)
		{
			if (vk == kVkShift && !st.shift_down)
				st.alt_down = other_down;
			else if (vk == kVkMenu && !st.alt_down)
				st.shift_down = other_down;
		}

		// 이 키가 채팅을 여는 키인가.
		inline bool is_chat_key(unsigned int vk, const chat_keys &keys)
		{
			for (unsigned int k : keys.k)
				if (k != 0 && vk == k)
					return true;
			return false;
		}
		inline bool is_chat_key(unsigned int vk, unsigned int chat_vk, unsigned int chat_vk2)
		{
			return (chat_vk != 0 && vk == chat_vk) || (chat_vk2 != 0 && vk == chat_vk2);
		}

		// F1~F24 — 이모트(F9)·치장(F10) 처럼 **같은 키를 한 번 더 눌러 닫는** 창의 키.
		// 열린 채로 다시 누르면 닫힌 것으로 보고 영문으로 돌린다. 글자 키(T)는 채팅 중에 그 글자를
		// 치는 것이라 이 규칙에서 뺀다.
		inline bool is_toggle_key(unsigned int vk) { return vk >= 0x70 && vk <= 0x87; }

		// 키를 눌렀을 때. english_requested = 메뉴를 닫으며 미뤄 둔 영문 전환
		// (메뉴 닫기는 렌더 스레드에서 일어나는데 입력기는 창 스레드에서만 바꿀 수 있다).
		// 채팅 키 목록 중 어느 것으로 열어도 같다.
		inline action on_key_down(state &st, bool enabled, bool korean_on_chat, const chat_keys &keys, unsigned int vk, bool overlay_blocking, bool english_requested)
		{
			track_modifier(st, vk, true);
			if (!enabled || overlay_blocking)
				return action::none;
			if (english_requested)
			{
				st.chat_open = false;
				st.english_on_release = false;
				st.whisper = false;
			}
			if (vk == kVkReturn && st.whisper)
				return action::none; // 귓속말 창은 Enter 로 보내도 안 닫힌다 — 다음 귓속말도 한글로
			if (vk == kVkReturn || vk == kVkEscape)
			{
				st.chat_open = false;
				st.whisper = false;
				st.english_on_release = true;
				return english_requested ? action::to_english : action::none;
			}
			if (is_chat_key(vk, keys))
			{
				if (!st.chat_open)
				{
					st.chat_open = true;
					st.english_on_release = false; // Enter→T 연타: 새 채팅은 한글로 남긴다
					if (korean_on_chat)
						return action::to_korean;
				}
				else if (is_toggle_key(vk))
				{
					// F9 로 연 이모트 창을 F9 로 다시 닫았다 — 바로 영문(누를 때. 뗄 때까지 기다릴 이유가 없다)
					st.chat_open = false;
					st.whisper = false;
					st.english_on_release = false;
					return action::to_english;
				}
			}
			return english_requested ? action::to_english : action::none;
		}
		// 예전 모양(채팅 키 1·2) — 호스트 테스트가 쓴다.
		inline action on_key_down(state &st, bool enabled, bool korean_on_chat, unsigned int chat_vk, unsigned int vk, bool overlay_blocking, bool english_requested, unsigned int chat_vk2 = 0)
		{
			chat_keys keys;
			keys.k[0] = chat_vk;
			keys.k[1] = chat_vk2;
			return on_key_down(st, enabled, korean_on_chat, keys, vk, overlay_blocking, english_requested);
		}

		// 키를 뗐을 때.
		inline action on_key_up(state &st, bool enabled, unsigned int vk, bool overlay_blocking)
		{
			track_modifier(st, vk, false);
			if ((vk == kVkShift || vk == kVkMenu) && st.alt_shift)
			{
				// 둘 중 먼저 떼는 키에서(Shift 를 계속 누르고 달려도 바로). 자판이 늦게 바뀌는 경우는
				// 창 스레드가 WM_INPUTLANGCHANGEREQUEST 뒤에 한 번 더 영문으로 돌린다.
				st.alt_shift = false;
				if (enabled && !overlay_blocking && !st.chat_open)
					return action::to_english;
			}
			if (!enabled || overlay_blocking)
				return action::none;
			if ((vk == kVkReturn || vk == kVkEscape) && st.english_on_release)
			{
				st.english_on_release = false;
				return action::to_english;
			}
			return action::none;
		}

		// 이 키를 뗀 뒤 입력기 상태를 읽어 화면 표시를 갱신할지. 무빙 키는 절대 아니다.
		inline bool reads_ime(unsigned int vk, const chat_keys &keys)
		{
			return vk == kVkReturn || vk == kVkEscape || vk == kVkHangul || vk == kVkMenu || vk == kVkRMenu ||
				is_chat_key(vk, keys);
		}
		inline bool reads_ime(unsigned int vk, unsigned int chat_vk, unsigned int chat_vk2 = 0)
		{
			return vk == kVkReturn || vk == kVkEscape || vk == kVkHangul || vk == kVkMenu || vk == kVkRMenu ||
				is_chat_key(vk, chat_vk, chat_vk2);
		}

		// 설정 파일에서 읽은 목록 정리: 0·256 이상·중복을 버리고 앞에서부터 kMaxChatKeys 개까지.
		template <typename It>
		inline chat_keys sanitize_chat_keys(It first, It last)
		{
			chat_keys c;
			int n = 0;
			for (; first != last && n < kMaxChatKeys; ++first)
			{
				const unsigned int v = static_cast<unsigned int>(*first);
				if (v == 0 || v >= 256 || is_chat_key(v, c))
					continue;
				c.k[n++] = v;
			}
			return c;
		}
	}
}
