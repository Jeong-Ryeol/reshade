/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_addon_compat.hpp 호스트 테스트.
// 순정 메뉴 창을 겨냥한 오버레이만 걸러야 한다 — 애드온이 자기 창으로 띄우는 오버레이까지 숨기면
// 그 애드온 화면이 통째로 사라진다.
#include "sherbet_addon_compat.hpp"
#include <cassert>
#include <cstdio>

using namespace sherbet::addon_compat;

// 순정 창 여섯 개의 ID 그대로 등록한 것(QuantV 방식)은 걸러진다.
static void test_bare_stock_ids()
{
	for (const char *const t : { "###home", "###addons", "###settings", "###statistics", "###log", "###about" })
		assert(targets_stock_window(t));
}

// 보이는 이름이 붙어 있어도 ImGui 에게는 같은 창이다(번역된 이름 포함).
static void test_named_stock_windows()
{
	assert(targets_stock_window("Home###home"));
	assert(targets_stock_window("Add-ons###addons"));
	assert(targets_stock_window("\xED\x99\x88###home")); // "홈###home"
}

// 애드온 자기 창은 그대로 그린다.
static void test_own_windows_kept()
{
	assert(!targets_stock_window("OSD"));
	assert(!targets_stock_window("QuantV"));
	assert(!targets_stock_window("Home"));            // '###' 없이 이름만 같으면 다른 창이다
	assert(!targets_stock_window("home"));
	assert(!targets_stock_window("My Tool###mytool"));
	assert(!targets_stock_window("###homepage"));     // 앞부분만 같은 것
	assert(!targets_stock_window("###Home"));         // ImGui ID 는 대소문자를 가린다
	assert(!targets_stock_window(""));
	assert(!targets_stock_window("###"));
}

// ID 는 첫 '###' 부터 끝까지다.
static void test_window_id()
{
	assert(window_id("Home###home") == "###home");
	assert(window_id("###log") == "###log");
	assert(window_id("Plain") == "Plain");
	assert(window_id("a##b###c") == "###c");
}

int main()
{
	test_bare_stock_ids();
	test_named_stock_windows();
	test_own_windows_kept();
	test_window_id();
	std::puts("sherbet_addon_compat_test: all passed");
	return 0;
}
