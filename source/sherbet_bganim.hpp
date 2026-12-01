/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// Sherbet 커스텀 배경 — 움직이는 GIF 의 계획·재생 순수 로직.
//
// 장면을 **다 풀어 두지 않는다.** 예전엔 모든 장면을 RAM 에 쌓느라 192MB 예산에 맞춰 1080p GIF 도
// 480px 근처까지 줄였고, 그걸 메뉴에 늘려 그려서 "화질이 많이 뭉개진다" 는 말을 들었다(판매자 실측).
// 지금은 풀기 스레드가 압축된 파일 바이트 + 디코더 캔버스 + 앞으로 보여 줄 몇 장(kAhead)만 들고
// 그때그때 푼다. 마지막 장 다음엔 디코더를 처음부터 다시 시작해 반복한다. 메모리가 장수와 상관없다.
//
// 크기 규칙(target_size): 키우지 않는다. 메뉴에 실제로 그려지는 크기(창을 덮도록 맞춘 크기)보다
// 원본이 클 때만, 그 크기 × kHeadroom 까지 줄인다. 긴 변은 kMaxSide 를 넘지 않는다. 줄일 땐 면적(상자) 필터.
//
// 시간: 재생은 '메뉴가 그려진 시간'으로만 흐른다(호출자가 그릴 때만 시계를 더한다). 시계로 지금 보여야 할
// 장의 '순번'(seq — 반복을 넘어 계속 세는 번호)을 구하고(seq_at), 준비된 장 가운데 그 순번 이하의 가장 늦은 장을
// 보여 준다(pick_ready). 풀기가 늦으면 늦은 장은 버린다 — 애니메이션이 느려지지 않는다.
// 실제 풀기(stb 의 GIF 한 장씩 풀기)는 sherbet_bganim.cpp — stb 내부 함수가 필요해 따로 둔다.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace sherbet
{
	namespace bganim
	{
		constexpr int kMaxSide = 1920;       // 긴 변 절대 상한(풀어 둔 장 한 장 = 최대 1920×1080×4 ≈ 8MB)
		constexpr double kHeadroom = 1.25;   // 그려지는 크기보다 이만큼은 여유를 둔다(창을 조금 키워도 덜 뭉개진다)
		constexpr int kAhead = 3;            // 미리 풀어 두는 장 수
		constexpr int64_t kMaxAnimCanvas = 3840ll * 2160; // 원본 캔버스가 이보다 크면 첫 장면만(풀 때 원본 크기 캔버스가 필요)
		constexpr int kMinDelayMs = 20;     // 브라우저처럼: 이보다 짧은 지연은
		constexpr int kDefaultDelayMs = 100; // 100ms 로 본다
		constexpr int64_t kIdleMs = 250;    // 메뉴가 이만큼 안 그려지면 풀기를 멈춘다

		inline int normalize_delay(int ms)
		{
			return ms < kMinDelayMs ? kDefaultDelayMs : ms;
		}

		struct size2 { int w = 0, h = 0; };

		// 남길 장면 크기. draw_w/h = 메뉴 창 크기(배경은 창을 덮도록 비율 유지로 늘려 그린다). 모르면 0 — 절대 상한만 쓴다.
		inline size2 target_size(int src_w, int src_h, float draw_w, float draw_h)
		{
			size2 o;
			if (src_w <= 0 || src_h <= 0)
				return o;
			double s = 1.0;
			if (draw_w > 0.0f && draw_h > 0.0f)
			{
				const double cover = std::max(static_cast<double>(draw_w) / src_w, static_cast<double>(draw_h) / src_h);
				s = std::min(1.0, cover * kHeadroom);
			}
			s = std::min(s, static_cast<double>(kMaxSide) / std::max(src_w, src_h));
			s = std::min(s, 1.0); // 키우지 않는다
			o.w = std::max(1, static_cast<int>(std::lround(src_w * s)));
			o.h = std::max(1, static_cast<int>(std::lround(src_h * s)));
			return o;
		}

		struct plan
		{
			int out_w = 0, out_h = 0; // 남길 장면 크기
			bool animate = false;     // false = 첫 장면만(멈춘 그림)
			bool too_big = false;     // 움직이는 GIF 인데 원본 캔버스가 너무 커서 첫 장면만 쓴다
		};

		inline plan make_plan(int w, int h, int frames, float draw_w, float draw_h)
		{
			plan p;
			if (w <= 0 || h <= 0 || frames <= 0)
				return p;
			const size2 t = target_size(w, h, draw_w, draw_h);
			p.out_w = t.w;
			p.out_h = t.h;
			if (frames == 1)
				return p; // 멈춘 GIF — 그냥 그림
			if (static_cast<int64_t>(w) * h > kMaxAnimCanvas)
			{
				p.too_big = true;
				return p;
			}
			p.animate = true;
			return p;
		}

		inline uint64_t frame_bytes(int w, int h)
		{
			return static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4u;
		}

		inline uint64_t total_ms(const std::vector<uint32_t> &delays)
		{
			uint64_t total = 0;
			for (const uint32_t d : delays)
				total += d;
			return total;
		}

		// 흐른 시간(ms) → 보여 줄 장 번호. 끝나면 처음부터(무한 반복). 길이 0 은 건너뛴다.
		inline size_t frame_at(const std::vector<uint32_t> &delays, uint64_t elapsed_ms)
		{
			const uint64_t total = total_ms(delays);
			if (delays.size() <= 1 || total == 0)
				return 0;
			uint64_t t = elapsed_ms % total;
			for (size_t i = 0; i < delays.size(); ++i)
			{
				if (t < delays[i])
					return i;
				t -= delays[i];
			}
			return delays.size() - 1;
		}

		// 흐른 시간(ms) → 보여 줄 장의 **순번**(반복을 넘어 계속 센다: 바퀴 × 장수 + 장 번호).
		// 풀기 스레드도 장마다 같은 식으로 순번을 매긴다(0,1,…,n-1,n,…). 순번 % 장수 = 장 번호.
		inline uint64_t seq_at(const std::vector<uint32_t> &delays, uint64_t elapsed_ms)
		{
			const uint64_t total = total_ms(delays);
			if (delays.size() <= 1 || total == 0)
				return 0;
			return (elapsed_ms / total) * delays.size() + frame_at(delays, elapsed_ms);
		}

		// 준비된 장들의 순번(오름차순) 가운데 지금 보여 줄 것: target 이하에서 가장 늦은 것. 없으면 -1(아직 이르다 —
		// 지금 보이는 장을 그대로 둔다). 그보다 앞선 장은 호출자가 버린다(늦게 풀린 장 = 건너뛴다).
		inline int pick_ready(const std::vector<uint64_t> &ready_seqs, uint64_t target)
		{
			int best = -1;
			for (size_t i = 0; i < ready_seqs.size(); ++i)
				if (ready_seqs[i] <= target)
					best = static_cast<int>(i);
			return best;
		}

		// 풀기 스레드가 이 장(순번 seq)을 크기 줄여 넘길 가치가 있나. 아직 안 지나간 장이면 넘긴다. 이미 지나간 장은
		// 줄이기를 건너뛰어 빨리 따라잡는다(GIF 는 앞 장 위에 그리는 방식이라 풀기 자체는 건너뛸 수 없다) — 다만
		// 마지막으로 넘긴 뒤 한 장 지연만큼 지났으면 늦었어도 넘긴다. 안 그러면 푸는 것 자체가 느린 PC 에서 화면이 멈춘다.
		inline bool worth_delivering(uint64_t seq, uint64_t target, int64_t ms_since_last_delivery, uint32_t delay_ms)
		{
			return seq >= target || ms_since_last_delivery >= static_cast<int64_t>(delay_ms);
		}

		// 한 바퀴를 다 푼 풀기 스레드가 다음 바퀴에 매길 첫 순번. 화면이 이미 한 바퀴 넘게 앞서 있으면(장 하나 푸는 데
		// 그 장의 지연보다 오래 걸리는 아주 큰 GIF·느린 PC) 화면이 있는 바퀴로 건너뛴다 — 뒤처짐이 한 바퀴를 넘게 쌓이지 않는다.
		inline uint64_t next_loop_seq(uint64_t seq_after_loop, uint64_t target, size_t frames)
		{
			if (frames == 0)
				return seq_after_loop;
			const uint64_t loop_start = (target / frames) * frames;
			return std::max(seq_after_loop, loop_start);
		}

		inline bool should_pause(int64_t now_ms, int64_t last_draw_ms)
		{
			return now_ms - last_draw_ms > kIdleMs;
		}

		inline int64_t steady_ms()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// GIF 헤더·블록만 훑는다(풀지 않는다). 캔버스 크기와 '끝까지 온전한' 장수, 장마다 지연을 센다.
		// 중간에 잘린 파일이면 complete=false 이고 잘린 장은 세지 않는다.
		// restore_prev = '이전 장면으로 되돌리기'(처리 방식 3)를 쓰는 장이 있다 — 그때만 두 장 전 캔버스를 들고 있는다.
		struct gif_info
		{
			int w = 0, h = 0, frames = 0;
			bool complete = false;
			bool restore_prev = false;
			std::vector<uint32_t> delays; // 장마다(정규화한 ms), frames 개
		};

		inline bool scan_gif(const uint8_t *p, size_t n, gif_info &out)
		{
			out = gif_info();
			if (p == nullptr || n < 13 || p[0] != 'G' || p[1] != 'I' || p[2] != 'F' || p[3] != '8' || (p[4] != '7' && p[4] != '9') || p[5] != 'a')
				return false;
			out.w = p[6] | (p[7] << 8);
			out.h = p[8] | (p[9] << 8);
			size_t pos = 13;
			if (p[10] & 0x80)
				pos += 3u * (1u << ((p[10] & 7) + 1));
			const auto skip_sub_blocks = [&]() {
				while (pos < n)
				{
					const size_t len = p[pos++];
					if (len == 0)
						return true;
					pos += len;
				}
				return false;
			};
			int pending_delay = 0; // 다음 장에 붙는 그래픽 제어 확장의 지연(1/100초)
			while (pos < n)
			{
				const uint8_t b = p[pos++];
				if (b == 0x3B)
				{
					out.complete = true;
					break;
				}
				if (b == 0x21)
				{
					if (pos >= n)
						break;
					const uint8_t kind = p[pos++];
					if (kind == 0xF9 && pos + 5 <= n && p[pos] >= 4)
					{
						if (((p[pos + 1] >> 2) & 7) == 3)
							out.restore_prev = true;
						pending_delay = p[pos + 2] | (p[pos + 3] << 8);
					}
					if (!skip_sub_blocks())
						break;
				}
				else if (b == 0x2C)
				{
					if (pos + 9 > n)
						break;
					const uint8_t fl = p[pos + 8];
					pos += 9;
					if (fl & 0x80)
						pos += 3u * (1u << ((fl & 7) + 1));
					++pos; // LZW 최소 코드 크기
					if (!skip_sub_blocks())
						break;
					++out.frames;
					out.delays.push_back(static_cast<uint32_t>(normalize_delay(pending_delay * 10)));
					pending_delay = 0;
				}
				else
				{
					break; // 알 수 없는 블록 = 깨진 파일
				}
			}
			return out.w > 0 && out.h > 0 && out.frames > 0;
		}

		enum class status : int { loading, playing, still, fallback, failed };

		struct ready_frame
		{
			uint64_t seq = 0;
			std::vector<uint8_t> px; // out_w × out_h × RGBA
		};

		// 풀기 스레드와 렌더 스레드가 같이 보는 상태. ring/w/h/delays/pl 은 lock 안에서만 만진다.
		struct shared
		{
			std::string file;                       // Sherbet-Backgrounds 기준 파일명(같은 파일이면 디바이스 리셋 뒤 다시 풀지 않는다)
			std::atomic<bool> cancel{ false };
			std::atomic<int64_t> last_draw_ms{ 0 }; // 렌더 스레드가 메뉴를 그릴 때마다 찍는다
			std::atomic<int> state{ static_cast<int>(status::loading) };
			std::atomic<uint64_t> target_seq{ 0 };  // 렌더 스레드가 지금 보여야 할 순번 — 풀기 스레드가 늦은 장을 버리는 데 쓴다
			std::atomic<uint64_t> decoded{ 0 };     // 푼 장 수(시험 장치가 읽는다)
			std::atomic<uint64_t> dropped{ 0 };     // 늦어서 버린 장 수(시험 장치가 읽는다)
			std::atomic<uint32_t> loops{ 0 };       // 처음부터 다시 푼 횟수
			std::mutex lock;
			int w = 0, h = 0, src_w = 0, src_h = 0;
			plan pl;
			std::vector<uint32_t> delays;           // 장마다 지연(ms) — 훑기에서 미리 안다
			std::deque<ready_frame> ring;           // 풀어 둔, 아직 안 보여 준 장(최대 kAhead)
			// 렌더 스레드 전용
			std::vector<uint8_t> current;           // 지금 텍스처에 있는 장(디바이스 리셋 뒤 텍스처를 다시 만들 때 쓴다)
			uint64_t shown_seq = UINT64_MAX;        // 지금 보이는 장의 순번(없으면 MAX)
			double clock_ms = 0.0;
			uint32_t uploads = 0; // 텍스처에 올린 횟수(시험 장치가 읽는다)
		};

		// 다른 스레드에서 path 를 풀기 시작한다(sherbet_bganim.cpp). draw_w/h = 지금 메뉴 창 크기(크기 규칙에 쓴다).
		std::shared_ptr<shared> start(const std::filesystem::path &path, const std::string &file, float draw_w, float draw_h);
	}
}
