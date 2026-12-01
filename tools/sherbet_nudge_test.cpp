/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_nudge.hpp 호스트 테스트 — 꺼진 유료 기능 알림과 자동 불러오기 판정.
// 화면에 무엇이 뜨는가(알림 문장·어떤 기능), 불러오기가 몇 번 도는가로 검사한다.
#include "sherbet_nudge.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace sherbet::nudge;

static const char kIme[] = "\xED\x95\x9C\xEA\xB8\x80 \xED\x82\xA4\xEB\xB0\x80\xEB\xA6\xBC \xEB\xB0\xA9\xEC\xA7\x80"; // 한글 키밀림 방지
static const char kBg[] = "\xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80 \xEC\x82\xAC\xEC\xA7\x84 \xEB\xB0\xB0\xEA\xB2\xBD"; // 커스텀 사진 배경

static void test_csv()
{
	assert(split_ids("").empty());
	assert(split_ids("a, b,,c").size() == 3);
	assert(has_id("imefix,custompicture", "custompicture"));
	assert(!has_id("imefix,custompicture", "custom"));  // 앞부분만 같은 것은 아니다
	assert(!has_id("imefix", ""));
	assert(add_id("", "imefix") == "imefix");
	assert(add_id("imefix", "imefix") == "imefix");      // 두 번 넣지 않는다
	assert(add_id("imefix", "custompicture") == "imefix,custompicture");
	assert(add_id("imefix", "a,b") == "imefix");         // 쉼표가 든 id 는 목록을 깨므로 거절
}

// 산 기능이 꺼져 있을 때만, 하나씩, 괜찮아요를 누른 것은 다시 안 뜬다.
static void test_off_notice()
{
	std::vector<paid_switch> sw = {
		{ "imefix", kIme, true, false },
		{ "custompicture", kBg, true, false },
	};
	const paid_switch *p = pick_off_notice(sw, "");
	assert(p != nullptr && std::strcmp(p->id, "imefix") == 0);
	p = pick_off_notice(sw, "imefix"); // [괜찮아요] 뒤에는 다음 것
	assert(p != nullptr && std::strcmp(p->id, "custompicture") == 0);
	assert(pick_off_notice(sw, "imefix,custompicture") == nullptr);

	sw[0].on = true; // 켜면 사라진다
	p = pick_off_notice(sw, "");
	assert(p != nullptr && std::strcmp(p->id, "custompicture") == 0);

	sw[1].owned = false; // 안 산 사람에게는 절대 안 뜬다(판매는 잠금 카드 몫)
	assert(pick_off_notice(sw, "") == nullptr);
}

// 문장: 받침에 맞는 조사.
static void test_notice_text()
{
	// 한글 키밀림 방지 → '지' 받침 없음 → "를"
	assert(off_notice_text(kIme) == std::string(kIme) + "\xEB\xA5\xBC \xEA\xB5\xAC\xEB\xA7\xA4\xED\x96\x88\xEB\x8A\x94\xEB\x8D\xB0 \xEA\xBA\xBC\xEC\xA0\xB8 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94");
	// 커스텀 사진 배경 → '경' 받침 있음 → "을"
	assert(std::strcmp(object_particle(kBg), "\xEC\x9D\x84") == 0);
	assert(std::strcmp(object_particle("GIF"), "\xEB\xA5\xBC") == 0);
	assert(std::strcmp(object_particle(""), "\xEB\xA5\xBC") == 0);
}

// 자동 불러오기 — 계정마다 한 번, 빠진 것이 있거나 목록이 없을 때만.
static void test_autofetch()
{
	// 새로 깔고 처음 로그인(목록 없음) → 한 번 받는다
	assert(should_autofetch(true, true, "123", "", false, 0, false));
	// 목록에 빠진 파일이 있다 → 받는다
	assert(should_autofetch(true, true, "123", "", true, 2, false));
	// 다 있다 → 안 받는다(이미 있는 것은 다시 받지 않는다)
	assert(!should_autofetch(true, true, "123", "", true, 0, false));
	// 이 계정은 이미 해 봤다 → 실패했어도 다시 안 돈다
	assert(!should_autofetch(true, true, "123", "999,123", true, 5, false));
	// 다른 계정으로 로그인하면 그 계정은 처음이다
	assert(should_autofetch(true, true, "777", "123", true, 5, false));
	// 로그인 전·인증 꺼진 빌드·계정 모름·이미 받는 중 → 안 한다
	assert(!should_autofetch(true, false, "123", "", false, 0, false));
	assert(!should_autofetch(false, true, "123", "", false, 0, false));
	assert(!should_autofetch(true, true, "", "", false, 0, false));
	assert(!should_autofetch(true, true, "123", "", false, 0, true));
}

// 한 번 시도하고 기록하면 그 뒤로 몇 프레임을 돌려도 다시 시작하지 않는다(루프 방지).
static void test_autofetch_runs_once()
{
	std::string done;
	int started = 0;
	for (int frame = 0; frame < 600; ++frame)
	{
		if (should_autofetch(true, true, "123", done, true, 3 /* 실패해서 계속 빠져 있다 */, false))
		{
			++started;
			done = add_id(done, "123");
		}
	}
	assert(started == 1);
}

int main()
{
	test_csv();
	test_off_notice();
	test_notice_text();
	test_autofetch();
	test_autofetch_runs_once();
	std::puts("sherbet_nudge_test: OK");
	return 0;
}
