/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// Sherbet 「배경 보기」 탭 — 순수 로직(ImGui·Windows 없음). tools/sherbet_bgview_test.cpp 가 검증한다.
//
// 메뉴 카드가 커스텀 배경을 가려서, 카드 없이 배경만 보여 주는 탭이다.
// 탭이 **보이는** 조건과 **머무는** 조건을 일부러 다르게 둔다:
//   들어가기  = 기능이 열려 있고 · 켜져 있고 · 그림이 올라와 있다
//   머물기    = 기능이 열려 있고 · 켜져 있다
// [다음] 을 누르면 그림을 새로 읽는 몇 프레임(GIF 는 다른 스레드가 첫 장면을 풀 때까지) 동안
// 텍스처가 비는데, 그때 '그림 없음' 으로 탭을 닫아 버리면 누를 때마다 홈으로 튕긴다.
// 기능을 끄면(잠금 화면 미리보기 포함) 그때는 홈으로 돌아간다.
#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace sherbet
{
	namespace bgview
	{
		// ⚠️ 탭 번호는 config·레일 표와 같은 계약이다(0~9 는 이미 쓰고 있다). 바꾸지 않는다.
		constexpr int kTab = 10;

		inline bool can_enter(bool unlocked, bool on, bool loaded) { return unlocked && on && loaded; }
		inline bool can_stay(bool unlocked, bool on) { return unlocked && on; }

		// 레일에 아이콘을 그릴까. 이미 이 탭에 있으면(새 그림을 읽는 중이어도) 계속 그린다 — 선택 표시가 사라지면 안 된다.
		inline bool rail_visible(bool unlocked, bool on, bool loaded, bool in_tab)
		{
			return can_enter(unlocked, on, loaded) || (in_tab && can_stay(unlocked, on));
		}

		// 이번 프레임에 실제로 그릴 탭. 이 탭인데 머물 수 없으면 홈(0).
		inline int resolve_tab(int tab, bool unlocked, bool on)
		{
			return (tab == kTab && !can_stay(unlocked, on)) ? 0 : tab;
		}

		// 배경 목록에 넣는 확장자(소문자, 점 포함). 설정 탭의 목록과 [이전]/[다음] 이 같은 판정을 쓴다.
		inline bool is_image_ext(const std::string &lower_ext)
		{
			return lower_ext == ".png" || lower_ext == ".jpg" || lower_ext == ".jpeg" || lower_ext == ".bmp" || lower_ext == ".tga" || lower_ext == ".gif";
		}

		// [이전](dir<0) / [다음](dir>0) 으로 고를 파일. files 는 아무 순서로 와도 된다(이름순으로 돈다).
		// 끝에서 다음은 처음으로, 처음에서 이전은 끝으로 돈다. 지금 파일이 목록에 없으면
		// 다음 = 첫 파일, 이전 = 마지막 파일. 목록이 비면 빈 문자열.
		inline std::string step(std::vector<std::string> files, const std::string &current, int dir)
		{
			if (files.empty())
				return std::string();
			std::sort(files.begin(), files.end());
			files.erase(std::unique(files.begin(), files.end()), files.end());
			const auto it = std::find(files.begin(), files.end(), current);
			const int n = static_cast<int>(files.size());
			if (it == files.end())
				return dir < 0 ? files.back() : files.front();
			const int i = static_cast<int>(it - files.begin());
			const int next = dir < 0 ? (i + n - 1) % n : (i + 1) % n;
			return files[static_cast<size_t>(next)];
		}
	}
}
