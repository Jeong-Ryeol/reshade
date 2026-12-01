/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_fxinfo.hpp 호스트 테스트 — 효과 한 줄 설명 찾기와 "실패한 효과를 프리셋이 쓰는가".
#include "sherbet_fxinfo.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace sherbet::fxinfo;

static void test_describe()
{
	assert(describe("DPX.fx") != nullptr);
	assert(describe("dpx.FX") == describe("DPX.fx")); // 대소문자 무시
	assert(describe("\xEC\xA7\x80\xEC\x83\x81\xEC\x83\xA4\xED\x94\x88.fx") != nullptr); // 지상샤픈.fx
	// 확인하지 못한 파일은 일부러 비워 둔다
	assert(describe("AmbientLight.fx") == nullptr);
	assert(describe("Clarity.fx") == nullptr);
	assert(describe("LiquidLens.fx") == nullptr);
	assert(describe("MyText.fx") == nullptr);
	assert(describe("MartysMods_LONGEXPOSURE.fx") == nullptr);
	assert(describe("") == nullptr);
	assert(describe("DPX") == nullptr); // 확장자까지 같아야 한다

	// 표 자체의 약속: 이름이 겹치지 않고, 설명은 짧고, 「 」 는 폰트에 없어서 쓰지 않는다.
	const auto &t = table();
	for (size_t i = 0; i < t.size(); ++i)
	{
		assert(std::strlen(t[i].text) > 0 && std::strlen(t[i].text) <= 90); // 한글 30자 안쪽
		assert(std::strstr(t[i].text, "\xE3\x80\x8C") == nullptr && std::strstr(t[i].text, "\xE3\x80\x8D") == nullptr);
		for (size_t j = i + 1; j < t.size(); ++j)
			assert(!same_name(t[i].file, t[j].file));
	}
}

static void test_preset_uses_effect()
{
	const std::vector<std::string> techs = { "DPX@DPX.fx", "Vibrance@Vibrance.fx", "CAS@cas.fx" };
	assert(preset_uses_effect(techs, "DPX.fx"));
	assert(preset_uses_effect(techs, "CAS.fx")); // 대소문자만 다르면 같은 파일
	assert(!preset_uses_effect(techs, "MartysMods_LONGEXPOSURE.fx"));
	assert(!preset_uses_effect(techs, "DPX.fxh"));
	assert(!preset_uses_effect({}, "DPX.fx"));
	// '@' 없는 옛 항목이 있으면 모른다 → 쓴다고 본다(빨간 오류 유지)
	assert(preset_uses_effect({ "DPX@DPX.fx", "OldTech" }, "MartysMods_LONGEXPOSURE.fx"));
}

// 빨간 "일부 이펙트를 로드하는 동안 오류" 를 띄울지 — 쓰는 효과가 하나라도 실패했을 때만.
static void test_any_failure_matters()
{
	const std::vector<std::string> techs = { "DPX@DPX.fx", "Vibrance@Vibrance.fx" };
	assert(!any_failure_matters(techs, { "MartysMods_LONGEXPOSURE.fx" }));
	assert(any_failure_matters(techs, { "MartysMods_LONGEXPOSURE.fx", "Vibrance.fx" }));
	assert(!any_failure_matters(techs, {}));
}

int main()
{
	test_describe();
	test_preset_uses_effect();
	test_any_failure_matters();
	std::puts("sherbet_fxinfo_test: OK");
	return 0;
}
