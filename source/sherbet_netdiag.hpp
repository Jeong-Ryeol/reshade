/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// Sherbet 서버 연결 실패 문구 — 순수 로직. tools/sherbet_netdiag_test.cpp 가 검증한다.
//
// 티켓 A8(2026-11-13, 7건): 인증 서버가 내려간 날 모두 "연결 실패" 만 보고 각자 인터넷·재설치를
// 의심했다. 윈도우가 "인터넷은 된다" 고 하는데 샤벳 서버만 안 되면 점검일 가능성이 크고,
// 윈도우가 "인터넷이 없다" 고 하면 그쪽을 먼저 말해 준다.
// 인터넷 판정은 윈도우 네트워크 목록 관리자(NLM)에게 묻기만 한다 — 다른 곳에 요청을 보내지 않는다.
#pragma once

namespace sherbet
{
	namespace netdiag
	{
		enum class internet { unknown, connected, offline };

		// 서버에 닿지 못한 응답인가(전송 실패 0, 서버 쪽 오류 5xx). 401·403 같은 답은 서버가 살아 있다는 뜻이다.
		inline bool unreachable(int http_status)
		{
			return http_status == 0 || http_status >= 500;
		}

		// 닿지 못했을 때 보여 줄 문구. 닿았으면 nullptr(호출부가 원래 문구를 쓴다).
		inline const char *failure_text(int http_status, internet net)
		{
			if (!unreachable(http_status))
				return nullptr;
			switch (net)
			{
			case internet::offline:
				return "\xEC\x9D\xB8\xED\x84\xB0\xEB\x84\xB7\xEC\x97\x90 \xEC\x97\xB0\xEA\xB2\xB0\xEB\x8F\xBC \xEC\x9E\x88\xEC\xA7\x80 \xEC\x95\x8A\xEC\x95\x84\xEC\x9A\x94. \xEC\x9D\xB8\xED\x84\xB0\xEB\x84\xB7\xEC\x9D\x84 \xED\x99\x95\xEC\x9D\xB8\xED\x95\x9C \xEB\x92\xA4 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x8B\x9C\xEB\x8F\x84\xED\x95\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94."; // "인터넷에 연결돼 있지 않아요. 인터넷을 확인한 뒤 다시 시도해 주세요."
			case internet::connected:
				return "\xEC\x83\xA4\xEB\xB2\xB3 \xEC\x84\x9C\xEB\xB2\x84 \xEC\xA0\x90\xEA\xB2\x80 \xEC\xA4\x91\xEC\x9D\xBC \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94. \xEC\x9E\xA0\xEC\x8B\x9C \xEB\x92\xA4 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x8B\x9C\xEB\x8F\x84\xED\x95\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94."; // "샤벳 서버 점검 중일 수 있어요. 잠시 뒤 다시 시도해 주세요."
			default:
				return "\xEC\x97\xB0\xEA\xB2\xB0 \xEC\x8B\xA4\xED\x8C\xA8"; // "연결 실패"(윈도우에 물어보지 못했을 때 — 예전 문구 그대로)
			}
		}
	}
}
