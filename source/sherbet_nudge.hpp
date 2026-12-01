/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// Sherbet "산 것을 못 쓰고 있다" 알림 — 순수 로직(ImGui·Windows·네트워크 없음).
// tools/sherbet_nudge_test.cpp 가 검증한다.
//
// 티켓 분석 A15(13건): 한글 키밀림 방지를 사 놓고 켜지 않았거나, 「내 전용 불러오기」를 안 눌러
// 프리셋·이펙트가 없는 채로 "왜 안 돼요" 를 묻는다. 판매자가 답할 때까지 1분~3일.
//
// 1) 꺼진 유료 기능 알림 — 홈 맨 위에 "<기능>을 구매했는데 꺼져 있어요 [켜기] [괜찮아요]".
//    ⚠️ **대신 켜지 않는다.** 켜는 것은 구매자의 [켜기] 클릭뿐이다(취향인 사람도 있다).
//    [괜찮아요] 는 기능마다 설정에 남겨 다시 묻지 않는다.
// 2) 자동 불러오기 — 로그인한 계정이 받을 프리셋·이펙트가 디스크에 없으면 버튼과 같은 불러오기를
//    **계정마다 한 번만** 대신 누른다. 실패해도 다시 돌지 않는다(한 번 시도하면 기록한다).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sherbet
{
	namespace nudge
	{
		// ── 쉼표로 이은 id 목록(설정 한 줄) ───────────────────────────────────
		inline std::vector<std::string> split_ids(const std::string &csv)
		{
			std::vector<std::string> out;
			size_t p = 0;
			while (p <= csv.size())
			{
				size_t e = csv.find(',', p);
				if (e == std::string::npos)
					e = csv.size();
				std::string id = csv.substr(p, e - p);
				while (!id.empty() && id.front() == ' ') id.erase(id.begin());
				while (!id.empty() && id.back() == ' ') id.pop_back();
				if (!id.empty())
					out.push_back(std::move(id));
				p = e + 1;
			}
			return out;
		}

		inline bool has_id(const std::string &csv, const std::string &id)
		{
			if (id.empty())
				return false;
			for (const std::string &s : split_ids(csv))
				if (s == id)
					return true;
			return false;
		}

		// 목록에 id 를 더한다(이미 있으면 그대로). 쉼표가 든 id 는 넣지 않는다 — 목록이 깨진다.
		inline std::string add_id(const std::string &csv, const std::string &id)
		{
			if (id.empty() || id.find(',') != std::string::npos || has_id(csv, id))
				return csv;
			std::string out;
			for (const std::string &s : split_ids(csv))
				out += s + ',';
			return out + id;
		}

		// ── 1) 꺼진 유료 기능 ────────────────────────────────────────────────
		struct paid_switch
		{
			const char *id;   // sherbet_paid.hpp 카탈로그 id(= 설정에 남기는 이름)
			const char *name; // 화면에 쓰는 이름
			bool owned;       // 역할이 있다(온라인 인증이 켜진 빌드에서 잠금이 풀려 있다)
			bool on;          // 그 기능의 큰 스위치
		};

		// 보여 줄 알림 하나(없으면 nullptr). 목록 순서대로 첫 번째 — 한 번에 하나만 띄운다.
		inline const paid_switch *pick_off_notice(const std::vector<paid_switch> &switches, const std::string &dismissed_csv)
		{
			for (const paid_switch &s : switches)
				if (s.owned && !s.on && !has_id(dismissed_csv, s.id))
					return &s;
			return nullptr;
		}

		// 마지막 글자에 받침이 있으면 "을", 없으면 "를". 한글 음절이 아니면 "를".
		inline const char *object_particle(const std::string &utf8)
		{
			// 끝에서 UTF-8 한 글자를 읽는다.
			size_t i = utf8.size();
			while (i > 0 && (static_cast<unsigned char>(utf8[i - 1]) & 0xC0) == 0x80)
				--i;
			if (i == 0 || utf8.size() - (i - 1) != 3)
				return "\xEB\xA5\xBC"; // "를"
			const unsigned char *b = reinterpret_cast<const unsigned char *>(utf8.data() + i - 1);
			const uint32_t cp = ((b[0] & 0x0Fu) << 12) | ((b[1] & 0x3Fu) << 6) | (b[2] & 0x3Fu);
			if (cp < 0xAC00 || cp > 0xD7A3)
				return "\xEB\xA5\xBC"; // "를"
			return ((cp - 0xAC00) % 28) != 0 ? "\xEC\x9D\x84" /* 을 */ : "\xEB\xA5\xBC" /* 를 */;
		}

		// "<기능 이름>을 구매했는데 꺼져 있어요"
		inline std::string off_notice_text(const std::string &name)
		{
			return name + object_particle(name) + " \xEA\xB5\xAC\xEB\xA7\xA4\xED\x96\x88\xEB\x8A\x94\xEB\x8D\xB0 \xEA\xBA\xBC\xEC\xA0\xB8 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94"; // " 구매했는데 꺼져 있어요"
		}

		// ── 2) 자동 불러오기 ────────────────────────────────────────────────
		//   account      로그인한 디스코드 계정 id(토큰의 sub). 모르면 빈 문자열 → 하지 않는다
		//   done_csv     이미 한 번 해 본 계정 목록(설정)
		//   have_cache   서버가 준 목록(sherbet.themes)이 디스크에 있다
		//   missing      그 목록에서 받을 수 있는데 디스크에 없는 파일 수
		// 목록이 아예 없으면(새로 깔고 처음 로그인) 무엇이 빠졌는지 알 길이 없으니 한 번 받아 본다 —
		// 불러오기는 이미 있는 파일은 건너뛰므로 다시 받는 것은 없다.
		inline bool should_autofetch(bool auth_on, bool authed, const std::string &account, const std::string &done_csv,
			bool have_cache, size_t missing, bool fetch_busy)
		{
			if (!auth_on || !authed || fetch_busy || account.empty())
				return false;
			if (has_id(done_csv, account))
				return false; // 계정마다 한 번 — 실패했어도 다시 돌지 않는다
			return !have_cache || missing > 0;
		}
	}
}
