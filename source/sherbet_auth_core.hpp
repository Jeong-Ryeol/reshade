/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// Sherbet 온라인 인증 — 순수 로직(플랫폼 비의존). WinInet/스레드/ImGui 등은 여기 넣지 않는다.
#pragma once

#include <string>
#include <vector>
#include <cstddef>
#include <stdexcept>

namespace sherbet
{
	namespace auth
	{
		struct start_result { bool ok = false; std::string state; std::string authorize_url; };
		struct poll_result { enum status_t { pending, ready, denied, error } status = error; std::string token; std::string reason; std::string name; };
		struct verify_result { bool ok = false; bool upstream_down = false; std::string sub; std::vector<std::string> roles; std::string name; };

		// "key" 다음의 문자열 값을 찾는다. 매우 단순: `"key"` 뒤 첫 `"`쌍의 내용을 읽되 \" \\ 만 언이스케이프.
		inline bool json_string(const std::string &body, const char *key, std::string &out)
		{
			std::string needle = std::string("\"") + key + "\"";
			std::size_t k = body.find(needle);
			if (k == std::string::npos) return false;
			std::size_t colon = body.find(':', k + needle.size());
			if (colon == std::string::npos) return false;
			// 값 시작(공백 스킵)
			std::size_t i = colon + 1;
			while (i < body.size() && (body[i] == ' ' || body[i] == '\t')) ++i;
			if (i >= body.size() || body[i] != '"') return false; // 문자열 아님
			++i;
			std::string v;
			for (; i < body.size(); ++i) {
				char c = body[i];
				if (c == '\\' && i + 1 < body.size()) { char n = body[++i]; v += (n == 'n' ? '\n' : n); continue; }
				if (c == '"') { out = v; return true; }
				v += c;
			}
			return false;
		}

		// 1=true, 0=false, -1=null 또는 없음/불리언 아님.
		inline int json_bool_or_null(const std::string &body, const char *key)
		{
			std::string needle = std::string("\"") + key + "\"";
			std::size_t k = body.find(needle);
			if (k == std::string::npos) return -1;
			std::size_t colon = body.find(':', k + needle.size());
			if (colon == std::string::npos) return -1;
			std::size_t i = colon + 1;
			while (i < body.size() && (body[i] == ' ' || body[i] == '\t')) ++i;
			if (body.compare(i, 4, "true") == 0) return 1;
			if (body.compare(i, 5, "false") == 0) return 0;
			return -1; // null 포함
		}

		// "key":["a","b"] → {"a","b"}
		inline std::vector<std::string> json_string_array(const std::string &body, const char *key)
		{
			std::vector<std::string> out;
			std::string needle = std::string("\"") + key + "\"";
			std::size_t k = body.find(needle);
			if (k == std::string::npos) return out;
			std::size_t lb = body.find('[', k);
			if (lb == std::string::npos) return out;
			std::size_t rb = body.find(']', lb);
			if (rb == std::string::npos) return out;
			for (std::size_t i = lb + 1; i < rb; ) {
				std::size_t q1 = body.find('"', i);
				if (q1 == std::string::npos || q1 >= rb) break;
				std::size_t q2 = body.find('"', q1 + 1);
				if (q2 == std::string::npos || q2 > rb) break;
				out.push_back(body.substr(q1 + 1, q2 - q1 - 1));
				i = q2 + 1;
			}
			return out;
		}

		inline start_result parse_start(const std::string &body)
		{
			start_result r;
			r.ok = json_string(body, "state", r.state) && json_string(body, "authorize_url", r.authorize_url);
			return r;
		}

		inline poll_result parse_poll(const std::string &body)
		{
			poll_result r;
			std::string status;
			if (!json_string(body, "status", status)) { r.status = poll_result::error; return r; }
			if (status == "pending") r.status = poll_result::pending;
			else if (status == "ready") { r.status = poll_result::ready; json_string(body, "token", r.token); json_string(body, "name", r.name); }
			else if (status == "denied") { r.status = poll_result::denied; json_string(body, "reason", r.reason); }
			else r.status = poll_result::error;
			return r;
		}

		inline verify_result parse_verify(const std::string &body, int http_status)
		{
			verify_result r;
			if (http_status == 0 || http_status >= 500) { r.upstream_down = true; return r; } // 전송 실패 또는 503/5xx
			const int v = json_bool_or_null(body, "valid");
			if (v == 1) {
				r.ok = true;
				json_string(body, "sub", r.sub);
				r.roles = json_string_array(body, "roles");
				json_string(body, "name", r.name);
			}
			return r; // v==0(구매자 아님) 또는 v==-1 → ok=false, upstream_down=false
		}

		struct token_cache { std::string token; std::string hwid; long long last_verified_unix = 0; };

		inline std::string serialize_cache(const token_cache &c)
		{
			std::string o;
			o += "token=" + c.token + "\n";
			o += "hwid=" + c.hwid + "\n";
			o += "last_verified=" + std::to_string(c.last_verified_unix) + "\n";
			return o;
		}

		inline bool parse_cache(const std::string &text, token_cache &out)
		{
			token_cache tmp;
			std::size_t i = 0;
			while (i < text.size()) {
				std::size_t eol = text.find('\n', i);
				std::string line = text.substr(i, eol == std::string::npos ? std::string::npos : eol - i);
				i = (eol == std::string::npos) ? text.size() : eol + 1;
				std::size_t eq = line.find('=');
				if (eq == std::string::npos) continue;
				std::string key = line.substr(0, eq), val = line.substr(eq + 1);
				while (!val.empty() && (val.back() == '\r' || val.back() == ' ')) val.pop_back();
				if (key == "token") tmp.token = val;
				else if (key == "hwid") tmp.hwid = val;
				else if (key == "last_verified") { try { tmp.last_verified_unix = std::stoll(val); } catch (...) { tmp.last_verified_unix = 0; } }
			}
			if (tmp.token.empty()) return false;
			out = tmp;
			return true;
		}

		// 토큰(JWT) 가운데 조각에서 문자열 클레임 하나("sub" = 디스코드 계정 id, "name" = 표시이름).
		// ⚠️ 서명은 검사하지 않는다 — **화면 표시와 계정 구분에만** 쓴다. 권한 판정은 서버 verify 몫이다.
		// 서버(PyJWT)는 한글을 \uXXXX 로 적어 보내므로 그것도 풀어 UTF-8 로 돌려준다. 없으면 빈 문자열.
		inline std::string token_claim(const std::string &jwt, const char *key)
		{
			const std::size_t d1 = jwt.find('.');
			const std::size_t d2 = d1 == std::string::npos ? std::string::npos : jwt.find('.', d1 + 1);
			if (d2 == std::string::npos)
				return std::string();
			// base64url → 바이트
			std::string json;
			unsigned int acc = 0;
			int bits = 0;
			for (std::size_t i = d1 + 1; i < d2; ++i)
			{
				const char c = jwt[i];
				int v;
				if (c >= 'A' && c <= 'Z') v = c - 'A';
				else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
				else if (c >= '0' && c <= '9') v = c - '0' + 52;
				else if (c == '-' || c == '+') v = 62;
				else if (c == '_' || c == '/') v = 63;
				else if (c == '=') break;
				else return std::string();
				acc = (acc << 6) | static_cast<unsigned int>(v);
				bits += 6;
				if (bits >= 8)
				{
					bits -= 8;
					json += static_cast<char>((acc >> bits) & 0xFFu);
				}
			}
			const std::string needle = std::string("\"") + key + "\"";
			std::size_t k = json.find(needle);
			if (k == std::string::npos)
				return std::string();
			k = json.find(':', k + needle.size());
			if (k == std::string::npos)
				return std::string();
			++k;
			while (k < json.size() && (json[k] == ' ' || json[k] == '\t'))
				++k;
			if (k >= json.size() || json[k] != '"')
				return std::string(); // 문자열이 아니다
			std::string out;
			auto put_utf8 = [&out](unsigned long cp) {
				if (cp < 0x80) out += static_cast<char>(cp);
				else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
				else if (cp < 0x10000) { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
				else { out += static_cast<char>(0xF0 | (cp >> 18)); out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
			};
			auto hex4 = [&json](std::size_t at, unsigned long &v) -> bool {
				if (at + 4 > json.size()) return false;
				v = 0;
				for (std::size_t j = at; j < at + 4; ++j)
				{
					const char h = json[j];
					v <<= 4;
					if (h >= '0' && h <= '9') v |= static_cast<unsigned long>(h - '0');
					else if (h >= 'a' && h <= 'f') v |= static_cast<unsigned long>(h - 'a' + 10);
					else if (h >= 'A' && h <= 'F') v |= static_cast<unsigned long>(h - 'A' + 10);
					else return false;
				}
				return true;
			};
			for (std::size_t i = k + 1; i < json.size(); ++i)
			{
				const char c = json[i];
				if (c == '"')
					return out;
				if (c != '\\' || i + 1 >= json.size()) { out += c; continue; }
				const char e = json[++i];
				if (e == 'u')
				{
					unsigned long cp = 0;
					if (!hex4(i + 1, cp)) return std::string();
					i += 4;
					// 서로게이트 쌍(이모지 등)
					unsigned long lo = 0;
					if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < json.size() && json[i + 1] == '\\' && json[i + 2] == 'u' && hex4(i + 3, lo) && lo >= 0xDC00 && lo <= 0xDFFF)
					{
						cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
						i += 6;
					}
					put_utf8(cp);
				}
				else if (e == 'n') out += '\n';
				else if (e == 't') out += '\t';
				else out += e; // \" \\ \/
			}
			return std::string(); // 닫는 따옴표가 없다
		}

		inline bool allow_offline(long long last_verified_unix, long long now_unix, long long grace_secs)
		{
			if (last_verified_unix <= 0) return false;
			return (now_unix - last_verified_unix) <= grace_secs;
		}

		enum class gate { locked, authed };

		inline gate decide(const verify_result &vr, const token_cache &cache, long long now_unix, long long grace_secs)
		{
			if (vr.ok) return gate::authed;                                   // 온라인 검증 통과(구매자)
			if (vr.upstream_down && !cache.token.empty() &&                   // 서버 다운 + 캐시 존재 + 그레이스 내
				allow_offline(cache.last_verified_unix, now_unix, grace_secs))
				return gate::authed;
			return gate::locked;                                              // 그 외(구매자 아님/그레이스 초과/토큰 없음)
		}
	}
}
