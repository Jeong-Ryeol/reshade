/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * SHERBET — 서드파티 애드온 오버레이 호환.
 *
 * 순정 리쉐이드 메뉴는 창 여섯 개다: Home###home, Add-ons###addons, Settings###settings,
 * Statistics###statistics, Log###log, About###about.
 * 어떤 애드온(QuantV 등)은 오버레이 제목을 '###home' 처럼 **그 창의 ID** 로 등록해서
 * 자기 콜백이 그 창 안에서 돌게 한다(창 위치·크기를 읽어 메뉴 배경을 따로 그리는 식).
 * Sherbet 메뉴에는 그 창들이 없다. 그대로 ImGui::Begin 하면 같은 ID 의 **빈 창이 새로 생겨**
 * 화면에 내용도 배경도 없는 창만 뜬다. 그런 오버레이는 그리지 않는다.
 */
#pragma once

#include <initializer_list>
#include <string_view>

namespace sherbet::addon_compat
{
	// ImGui 창 ID 는 제목의 '###' 부터다(그 앞의 보이는 이름은 ID 에 들어가지 않는다).
	inline std::string_view window_id(std::string_view title)
	{
		const size_t at = title.find("###");
		return at == std::string_view::npos ? title : title.substr(at);
	}

	// 순정 메뉴 창에 붙으려는 오버레이인가.
	inline bool targets_stock_window(std::string_view title)
	{
		const std::string_view id = window_id(title);
		for (const std::string_view stock : { "###home", "###addons", "###settings", "###statistics", "###log", "###about" })
			if (id == stock)
				return true;
		return false;
	}
}
