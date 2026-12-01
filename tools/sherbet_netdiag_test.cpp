/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_netdiag.hpp 호스트 테스트 — 연결 실패 때 구매자가 보는 문구.
#include "sherbet_netdiag.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace sherbet::netdiag;

static const char kServer[] = "\xEC\x83\xA4\xEB\xB2\xB3 \xEC\x84\x9C\xEB\xB2\x84 \xEC\xA0\x90\xEA\xB2\x80 \xEC\xA4\x91\xEC\x9D\xBC \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94. \xEC\x9E\xA0\xEC\x8B\x9C \xEB\x92\xA4 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x8B\x9C\xEB\x8F\x84\xED\x95\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94.";
static const char kLegacy[] = "\xEC\x97\xB0\xEA\xB2\xB0 \xEC\x8B\xA4\xED\x8C\xA8";

int main()
{
	// 인터넷은 되는데 샤벳 서버가 응답이 없다(끊김 0 · 502/503) → 점검 문구
	assert(std::strcmp(failure_text(0, internet::connected), kServer) == 0);
	assert(std::strcmp(failure_text(503, internet::connected), kServer) == 0);
	// 인터넷이 없다 → 인터넷 문구(점검이라고 하지 않는다)
	const char *off = failure_text(0, internet::offline);
	assert(off != nullptr && std::strcmp(off, kServer) != 0 && std::strstr(off, "\xEC\x9D\xB8\xED\x84\xB0\xEB\x84\xB7") != nullptr); // "인터넷"
	// 윈도우에 못 물어봤다 → 예전 문구
	assert(std::strcmp(failure_text(0, internet::unknown), kLegacy) == 0);
	// 서버가 답했다(200/401/403/404) → 이 문구들을 쓰지 않는다
	assert(failure_text(200, internet::connected) == nullptr);
	assert(failure_text(401, internet::offline) == nullptr);
	assert(failure_text(404, internet::connected) == nullptr);
	assert(unreachable(0) && unreachable(500) && !unreachable(499));
	std::puts("sherbet_netdiag_test: OK");
	return 0;
}
