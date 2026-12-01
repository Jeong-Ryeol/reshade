/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_bgview.hpp 호스트 테스트 — 「배경 보기」 탭이 언제 보이고, 언제 홈으로 돌아가고,
// [이전]/[다음] 이 어떤 파일을 고르는지.
#include "sherbet_bgview.hpp"
#include <cassert>
#include <cstdio>

using namespace sherbet::bgview;

// 산 사람이 켜고 그림이 올라와 있을 때만 레일에 보인다.
static void test_rail_visibility()
{
	assert(rail_visible(true, true, true, false));
	assert(!rail_visible(false, true, true, false)); // 안 산 사람
	assert(!rail_visible(true, false, true, false)); // 꺼 둠
	assert(!rail_visible(true, true, false, false)); // 그림 없음(파일 미선택·읽기 실패)
	// 탭 안에서 [다음] 을 눌러 새 그림을 읽는 동안에는 아이콘이 사라지지 않는다.
	assert(rail_visible(true, true, false, true));
	// 그래도 기능을 끄면 사라진다.
	assert(!rail_visible(true, false, false, true));
	assert(!rail_visible(false, true, true, true));
}

// 기능을 끄면 홈으로, 다른 탭은 건드리지 않는다.
static void test_fallback_home()
{
	assert(resolve_tab(kTab, true, true) == kTab);
	assert(resolve_tab(kTab, true, false) == 0);
	assert(resolve_tab(kTab, false, true) == 0); // 잠금 화면 미리보기를 켰을 때
	assert(resolve_tab(3, false, false) == 3);
	assert(resolve_tab(0, false, false) == 0);
}

// 탭 번호는 이미 쓰는 0~9 와 겹치지 않는다(설정에 저장되는 번호다).
static void test_tab_number_is_new()
{
	for (int used = 0; used <= 9; ++used)
		assert(kTab != used);
}

static void test_step_cycles_by_name()
{
	const std::vector<std::string> files = { "c.png", "a.jpg", "b.gif" }; // 디렉터리 순서는 제각각
	assert(step(files, "a.jpg", +1) == "b.gif");
	assert(step(files, "b.gif", +1) == "c.png");
	assert(step(files, "c.png", +1) == "a.jpg"); // 끝 → 처음
	assert(step(files, "a.jpg", -1) == "c.png"); // 처음 → 끝
	assert(step(files, "c.png", -1) == "b.gif");
}

static void test_step_edges()
{
	assert(step({}, "a.png", +1).empty());
	assert(step({ "only.png" }, "only.png", +1) == "only.png");
	assert(step({ "only.png" }, "only.png", -1) == "only.png");
	// 지금 파일이 지워졌으면 다음 = 첫 파일, 이전 = 마지막 파일
	assert(step({ "b.png", "a.png" }, "gone.png", +1) == "a.png");
	assert(step({ "b.png", "a.png" }, "gone.png", -1) == "b.png");
	assert(step({ "b.png", "a.png" }, "", +1) == "a.png");
}

static void test_image_ext_matches_settings_list()
{
	for (const char *e : { ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".gif" })
		assert(is_image_ext(e));
	for (const char *e : { ".txt", ".webp", ".PNG", "", ".ini" }) // 대문자는 호출부가 소문자로 바꿔서 넘긴다
		assert(!is_image_ext(e));
}

int main()
{
	test_rail_visibility();
	test_fallback_home();
	test_tab_number_is_new();
	test_step_cycles_by_name();
	test_step_edges();
	test_image_ext_matches_settings_list();
	std::puts("sherbet_bgview_test: OK");
	return 0;
}
