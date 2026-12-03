/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// Sherbet 휴대폰 커서 — 순수 로직(플랫폼 비의존).
// tools/sherbet_phone_test.cpp 가 이 헤더를 그대로 컴파일해 검증한다.
//
// 서버 휴대폰은 K 로 열고, 왼쪽 Alt 를 눌러야 마우스 커서가 뜬다. 열 때마다 Alt 를 대신 눌러 준다.
//
// ⚠️ 리쉐이드는 휴대폰이 열렸는지 모른다. K 를 눌렀다는 것만 안다. 그래서 '글자 K 를 치는 중' 을 두 겹으로 거른다:
//    1) 채팅이 열려 있다고 보는 중이면 안 누른다 — 키밀림 방지와 같은 규칙(채팅 키로 열림, Enter·Esc 로 닫힘).
//    2) 커서가 이미 떠 있으면 안 누른다 — 커서가 뜬 채 글을 치는 창(휴대폰 입력칸·가게 화면)이 여기서 걸러지고,
//       켜져 있는 커서를 Alt 로 도로 끄는 일도 없다.
// ⚠️ 한 번만 보낸다. 커서가 안 떴다고 다시 보내지 않는다 — 커서 상태를 못 읽는 환경이면 두 번째 Alt 가 커서를 끈다.
// ⚠️ Shift·Ctrl·Alt 를 누르고 있는 동안은 미룬다. 왼쪽 Alt+Shift 는 윈도우 자판 전환 단축키다(sherbet_ime.hpp).
//    달리면서(Shift) 휴대폰을 열 때마다 자판이 넘어가면 한글이 되어 무빙이 밀린다.
// ⚠️ 누른 Alt 는 어떤 경우에도 뗀다(옵션을 끄거나 다른 창으로 가도). 안 떼면 게임에 눌린 채로 남는다.
//
// 시각은 호출자가 넣어 준다(단조 시계, 밀리초). 그래야 테스트가 임의의 시각을 먹일 수 있다.
#pragma once

#include "sherbet_ime.hpp"

namespace sherbet
{
	namespace phone
	{
		constexpr unsigned int kPhoneKey = 'K';
		constexpr unsigned int kCursorKey = 0xA4; // 왼쪽 Alt

		// K 를 누른 뒤 Alt 를 누르기까지. 누르자마자 보내면 휴대폰이 뜨기 전이라 안 먹는다.
		constexpr int kOpenWaitMs = 150;
		// Alt 를 누르고 있는 시간. 누르자마자 떼면 그 사이에 게임 프레임이 안 지나가 못 본다(sherbet_sidenotice.hpp 와 같은 값).
		constexpr int kKeyHoldMs = 80;
		// 보낼 수 없는 상태(Shift 를 누르고 달리는 중 등)가 이만큼 이어지면 그만둔다. 한참 뒤에 뜬금없이 눌리면 안 된다.
		constexpr int kGiveUpMs = 1000;

		enum class action
		{
			none,
			press,   // 왼쪽 Alt 를 누른다
			release, // 왼쪽 Alt 를 뗀다
		};

		struct state
		{
			ime::move_hold move;      // 채팅 중 이동 키를 길게 눌렀는지
			long long fire_at = 0;    // Alt 를 누를 시각. 0 = 기다리는 것 없음
			long long release_at = 0; // Alt 를 뗄 시각. 0 = 누르고 있지 않음
		};

		// 채팅이 열려 있다고 보는 중인가 — 키밀림 방지의 규칙(채팅 키로 열림, Enter·Esc·같은 F키로 닫힘)을 그대로 쓴다.
		// 그 옵션이 꺼져 있어도 따로 따라간다. 게임에 들어간 키를 누를 때마다 부르고, 돌려준 값을 다음에 다시 넣는다.
		inline bool chat_after_key(bool chat_open, const ime::chat_keys &keys, unsigned int vk)
		{
			ime::state st;
			st.chat_open = chat_open;
			ime::on_key_down(st, true, false, keys, vk, false, false);
			return st.chat_open;
		}

		// 채팅을 마우스로 닫으면 Enter 도 Esc 도 안 온다. 그대로 두면 채팅 중으로 남아 휴대폰을 열어도 안 눌린다.
		// 이동 키 하나를 길게 누르면 타자가 아니라 무빙이다 → 채팅이 끝난 것으로 본다(귓속말과 같은 규칙). 끝났으면 true.
		inline bool chat_ended_by_moving(state &st, long long now, bool chat_open, const bool down[ime::kMoveKeys])
		{
			return ime::moved_out_of_whisper(st.move, static_cast<double>(now) / 1000.0, chat_open, down);
		}

		struct frame
		{
			bool enabled = false;
			bool key_pressed = false;    // 휴대폰 키를 이번 프레임에 눌렀다(게임에 들어간 것만, 자동 반복 제외)
			bool typing = false;         // 채팅·귓속말에 글을 치는 중
			bool cursor_visible = false; // 마우스 커서가 지금 떠 있다
			bool can_send = false;       // 게임 창이 앞에 있고 우리 메뉴가 닫혀 있다
			bool modifier_down = false;  // Shift·Ctrl·Alt 를 누르고 있다
		};

		// 매 프레임 부른다. 돌려준 대로 왼쪽 Alt 를 누르거나 뗀다.
		inline action tick(state &st, long long now, const frame &f)
		{
			if (st.release_at != 0)
			{
				if (now < st.release_at)
					return action::none;
				st.release_at = 0;
				return action::release;
			}
			if (!f.enabled)
			{
				st.fire_at = 0;
				return action::none;
			}

			if (f.key_pressed && st.fire_at == 0 && f.can_send && !f.cursor_visible && !f.typing)
				st.fire_at = now + kOpenWaitMs;
			if (st.fire_at == 0 || now < st.fire_at)
				return action::none;

			// 그 사이 커서가 떴거나(K 가 연 것이 커서 있는 창이다) 다른 창으로 갔으면 그만둔다
			if (f.cursor_visible || !f.can_send || now - st.fire_at > kGiveUpMs)
			{
				st.fire_at = 0;
				return action::none;
			}
			if (f.modifier_down)
				return action::none; // 뗄 때까지 미룬다

			st.fire_at = 0;
			st.release_at = now + kKeyHoldMs;
			return action::press;
		}
	}
}
