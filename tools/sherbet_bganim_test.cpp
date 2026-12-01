/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// sherbet_bganim.hpp 호스트 테스트.
// "그려지는 크기보다 크면만 줄이고(키우지 않고), 빠르기는 그대로, 늦으면 장을 건너뛰고, 끝나면 처음부터" 를 못 박는다.
// 사용자가 보는 것 — 몇 px 로 그려지나, 몇 ms 에 몇 번째 장면이 보이는가 — 로 검사한다.
#include "sherbet_bganim.hpp"
#include <cassert>
#include <cstdio>

using namespace sherbet::bganim;

// 판매자 실측 환경: 2560×1440 화면에서 메뉴 창 약 843×924. 배경은 창을 덮도록(cover) 늘려 그린다.
static const float kWinW = 843.0f, kWinH = 924.0f;

// 1080p GIF 는 이 창을 덮으려면 0.86배가 필요하다 → 여유(1.25배)를 두면 원본 그대로(줄이지 않는다).
// 예전엔 장수 예산 때문에 480px 까지 줄였다 — "화질이 뭉개진다" 의 원인.
static void test_1080p_kept_sharp()
{
	const size2 t = target_size(1920, 1080, kWinW, kWinH);
	assert(t.w == 1920 && t.h == 1080);
	const plan p = make_plan(1920, 1080, 200, kWinW, kWinH); // 200장이어도 같다 — 크기는 장수와 상관없다
	assert(p.animate && !p.too_big && p.out_w == 1920 && p.out_h == 1080);
	assert(make_plan(1920, 1080, 5000, kWinW, kWinH).out_w == 1920);
}

// 키우지 않는다.
static void test_never_upscale()
{
	const size2 t = target_size(320, 240, kWinW, kWinH);
	assert(t.w == 320 && t.h == 240);
	const size2 u = target_size(320, 240, 3000.0f, 3000.0f);
	assert(u.w == 320 && u.h == 240);
}

// 그려지는 크기보다 훨씬 크면 그 크기 × 여유까지 줄인다. 긴 변은 절대 상한을 넘지 않는다.
static void test_downscale_to_drawn_size()
{
	// 4K: 창을 덮는 배율 0.428 × 1.25 = 0.535 → 2054×1155 → 긴 변 상한 1920
	const size2 a = target_size(3840, 2160, kWinW, kWinH);
	assert(a.w == kMaxSide && a.h == 1080);
	// 작은 창(400×300)에 1920×1080: 덮는 배율 max(0.208, 0.278)=0.278 × 1.25 = 0.347 → 667×375
	const size2 b = target_size(1920, 1080, 400.0f, 300.0f);
	assert(b.w == 667 && b.h == 375);
	assert(b.w * 1.0f >= 400.0f && b.h * 1.0f >= 300.0f); // 그려지는 크기보다는 늘 크거나 같다(늘려 그리지 않는다)
	// 창 크기를 모르면 절대 상한만
	const size2 c = target_size(2560, 1440, 0.0f, 0.0f);
	assert(c.w == kMaxSide && c.h == 1080);
	// 세로로 긴 GIF
	const size2 d = target_size(1080, 3000, kWinW, kWinH);
	assert(d.h <= kMaxSide && d.w >= 1 && d.h * 1.0f >= kWinH);
}

// 어떤 크기·창이든: 결과는 원본 이하, 긴 변 상한 이하, (원본이 충분히 크면) 창을 덮을 만큼은 된다.
static void test_size_invariants()
{
	const int sizes[][2] = { { 100, 100 }, { 480, 270 }, { 800, 600 }, { 1280, 720 }, { 1920, 1080 }, { 2560, 1440 }, { 3840, 2160 }, { 5000, 300 }, { 300, 5000 } };
	const float wins[][2] = { { 0, 0 }, { 540, 560 }, { 843, 924 }, { 1280, 1100 }, { 2560, 1440 } };
	for (const auto &s : sizes)
		for (const auto &w : wins)
		{
			const size2 t = target_size(s[0], s[1], w[0], w[1]);
			assert(t.w >= 1 && t.h >= 1 && t.w <= s[0] && t.h <= s[1]);
			assert(t.w <= kMaxSide && t.h <= kMaxSide);
			const double cover = w[0] > 0 ? std::max(w[0] / t.w, w[1] / t.h) : 0.0;
			if (w[0] > 0 && t.w < s[0] && std::max(t.w, t.h) < kMaxSide)
				assert(cover <= 1.0 / kHeadroom * 1.01 + 1e-6); // 줄였다면 여유만큼은 남겼다
		}
}

// 멈춘 GIF(1장)는 그림이다. 원본 캔버스가 너무 큰 움직이는 GIF 는 첫 장면만(too_big).
static void test_still_and_too_big()
{
	const plan s = make_plan(640, 480, 1, kWinW, kWinH);
	assert(!s.animate && !s.too_big && s.out_w == 640);
	const plan huge = make_plan(7680, 4320, 10, kWinW, kWinH);
	assert(huge.too_big && !huge.animate && huge.out_w == kMaxSide);
	assert(!make_plan(7680, 4320, 1, kWinW, kWinH).too_big);
	assert(make_plan(3840, 2160, 10, kWinW, kWinH).animate); // 4K 까지는 움직인다
}

static void test_invalid()
{
	assert(make_plan(0, 100, 5, kWinW, kWinH).out_w == 0);
	assert(make_plan(100, 0, 5, kWinW, kWinH).out_w == 0);
	assert(make_plan(100, 100, 0, kWinW, kWinH).out_w == 0);
}

// 브라우저처럼: 20ms 미만은 100ms.
static void test_normalize_delay()
{
	assert(normalize_delay(0) == 100);
	assert(normalize_delay(19) == 100);
	assert(normalize_delay(20) == 20);
	assert(normalize_delay(70) == 70);
}

// 몇 ms 에 몇 번째 장면이 보이는가. 끝나면 처음부터.
static void test_frame_at()
{
	const std::vector<uint32_t> d = { 100, 50, 200 };
	assert(frame_at(d, 0) == 0);
	assert(frame_at(d, 99) == 0);
	assert(frame_at(d, 100) == 1);
	assert(frame_at(d, 150) == 2);
	assert(frame_at(d, 350) == 0);            // 한 바퀴
	assert(frame_at(d, 350 * 1000 + 120) == 1); // 오래 켜 둬도
	assert(frame_at(d, UINT64_MAX) < 3);
	assert(frame_at({}, 1234) == 0);
	assert(frame_at({ 100 }, 1234) == 0);
	assert(frame_at({ 0, 0, 0 }, 1234) == 0);
}

// 순번 — 반복을 넘어 계속 센다(풀기 스레드가 처음부터 다시 풀어도 순번은 이어진다).
static void test_seq_loops()
{
	const std::vector<uint32_t> d = { 100, 50, 200 }; // 한 바퀴 350ms, 3장
	assert(seq_at(d, 0) == 0);
	assert(seq_at(d, 149) == 1);
	assert(seq_at(d, 349) == 2);
	assert(seq_at(d, 350) == 3);  // 두 번째 바퀴 첫 장
	assert(seq_at(d, 350 + 100) == 4);
	assert(seq_at(d, 350 * 10 + 160) == 32);
	assert(seq_at(d, 350 * 10 + 160) % d.size() == frame_at(d, 350 * 10 + 160)); // 순번 % 장수 = 보이는 장
	assert(seq_at({ 100 }, 5000) == 0); // 한 장짜리는 늘 0
	// 시간이 흐르면 순번은 줄지 않는다
	uint64_t prev = 0;
	for (uint64_t t = 0; t < 5000; t += 7)
	{
		const uint64_t s = seq_at(d, t);
		assert(s >= prev);
		prev = s;
	}
}

// 준비된 장 고르기 — 풀기가 늦으면 늦은 장은 건너뛴다(느려지지 않는다), 이르면 지금 장을 그대로.
static void test_pick_ready_drops_late()
{
	assert(pick_ready({}, 5) == -1);
	assert(pick_ready({ 6, 7, 8 }, 5) == -1);   // 다 이르다 — 지금 보이는 장 그대로
	assert(pick_ready({ 5, 6, 7 }, 5) == 0);
	assert(pick_ready({ 3, 4, 5 }, 5) == 2);    // 3·4 는 늦었다 — 5 를 보여 주고 3·4 는 버린다
	assert(pick_ready({ 3, 4 }, 9) == 1);       // 많이 늦었다 — 있는 것 중 가장 늦은 장
	assert(worth_delivering(5, 5, 0, 33) && worth_delivering(6, 5, 0, 33));
	assert(!worth_delivering(4, 5, 10, 33));   // 이미 지나간 장은 줄이지 않고 건너뛰어 따라잡는다
	assert(worth_delivering(4, 5, 40, 33));    // 그래도 한 장 지연이 넘도록 아무것도 못 넘겼으면 늦어도 넘긴다(화면이 멈추지 않게)
}

// 30fps(33ms) GIF 를 장당 50ms 걸려 푸는 느린 PC: 애니메이션 시간은 그대로 흐르고, 장이 건너뛰어진다.
static void test_slow_decoder_simulation()
{
	const std::vector<uint32_t> d(30, 33); // 30장, 한 바퀴 990ms
	std::vector<uint64_t> ring;
	uint64_t next_seq = 0, shown = UINT64_MAX, max_lag = 0;
	double clock = 0.0, decode_ready_at = 0.0, last_delivery = 0.0;
	int shown_changes = 0;
	for (int frame = 0; frame < 600; ++frame) // 60fps 로 10초
	{
		clock += 1000.0 / 60.0;
		const uint64_t target = seq_at(d, static_cast<uint64_t>(clock));
		// 풀기 스레드: 50ms 마다 한 장. 링이 차면 쉰다. 지나간 장은 풀기만 하고 넘기지 않는다.
		while (decode_ready_at <= clock && ring.size() < static_cast<size_t>(kAhead))
		{
			if (worth_delivering(next_seq, target, static_cast<int64_t>(decode_ready_at - last_delivery), d[next_seq % d.size()]))
			{
				ring.push_back(next_seq);
				last_delivery = decode_ready_at;
			}
			++next_seq;
			if (next_seq % d.size() == 0)
				next_seq = next_loop_seq(next_seq, target, d.size()); // 바퀴 끝 — 화면이 앞서 있으면 따라잡는다
			decode_ready_at += 50.0;
		}
		const int p = pick_ready(ring, target);
		if (p >= 0)
		{
			if (ring[static_cast<size_t>(p)] != shown)
				++shown_changes;
			shown = ring[static_cast<size_t>(p)];
			ring.erase(ring.begin(), ring.begin() + p + 1);
		}
		if (shown != UINT64_MAX)
		{
			assert(shown <= target);                 // 미래 장을 먼저 보여 주지 않는다
			if (frame > 120)
				max_lag = std::max<uint64_t>(max_lag, target - shown);
		}
	}
	// 10초면 10바퀴(300장) 분량의 시간이 흘렀다. 느려서 전부는 못 보여 줘도 바퀴 수는 시간 그대로다.
	const uint64_t end_target = seq_at(d, static_cast<uint64_t>(clock));
	assert(end_target / d.size() == 10);
	// 뒤처짐이 쌓이지 않는다 — 10초 내내 보이는 장은 두 바퀴 안쪽으로 따라와 있다(바퀴마다 따라잡는다. 느려지지 않았다).
	assert(shown != UINT64_MAX && end_target - shown < 2 * d.size());
	assert(max_lag < 2 * d.size());
	assert(shown_changes < 300 && shown_changes > 100); // 화면은 계속 바뀌고(멈추지 않음), 일부는 건너뛰었다
	assert(next_loop_seq(30, 95, 30) == 90 && next_loop_seq(60, 61, 30) == 60 && next_loop_seq(5, 0, 0) == 5);
}

static void test_should_pause()
{
	assert(!should_pause(1000, 1000));
	assert(!should_pause(1000 + kIdleMs, 1000));
	assert(should_pause(1001 + kIdleMs, 1000));
}

// ── GIF 훑기 ──
static void put16(std::vector<uint8_t> &v, int x) { v.push_back(static_cast<uint8_t>(x & 0xFF)); v.push_back(static_cast<uint8_t>(x >> 8)); }

// w×h, frames 장짜리 최소 GIF(전역 팔레트 2색, 장마다 그래픽 제어 확장 + 1바이트 짜리 데이터 블록).
// delay_cs = 장마다 지연(1/100초), dispose = 처리 방식
static std::vector<uint8_t> make_gif(int w, int h, int frames, bool trailer = true, bool local_palette = false, int delay_cs = 10, int dispose = 0)
{
	std::vector<uint8_t> v = { 'G', 'I', 'F', '8', '9', 'a' };
	put16(v, w); put16(v, h);
	v.push_back(0x80); v.push_back(0); v.push_back(0);
	for (int i = 0; i < 6; ++i) v.push_back(0); // 2색 팔레트
	const uint8_t app[] = { 0x21, 0xFF, 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 3, 1, 0, 0, 0 };
	v.insert(v.end(), app, app + sizeof(app));
	for (int f = 0; f < frames; ++f)
	{
		const uint8_t gce[] = { 0x21, 0xF9, 4, static_cast<uint8_t>(dispose << 2), static_cast<uint8_t>(delay_cs + f), 0, 0, 0 };
		v.insert(v.end(), gce, gce + sizeof(gce));
		v.push_back(0x2C); put16(v, 0); put16(v, 0); put16(v, w); put16(v, h);
		v.push_back(local_palette ? 0x81 : 0x00);
		if (local_palette) for (int i = 0; i < 12; ++i) v.push_back(0);
		v.push_back(2);
		v.push_back(2); v.push_back(0x44); v.push_back(0x01);
		v.push_back(0);
	}
	if (trailer) v.push_back(0x3B);
	return v;
}

static void test_scan_gif()
{
	gif_info gi;
	const std::vector<uint8_t> a = make_gif(320, 200, 7);
	assert(scan_gif(a.data(), a.size(), gi));
	assert(gi.w == 320 && gi.h == 200 && gi.frames == 7 && gi.complete && !gi.restore_prev);
	// 지연도 장마다 읽는다(1/100초 → ms). 장 f 는 10+f cs.
	assert(gi.delays.size() == 7 && gi.delays[0] == 100 && gi.delays[6] == 160);

	const std::vector<uint8_t> b = make_gif(16, 16, 3, true, true);
	assert(scan_gif(b.data(), b.size(), gi) && gi.frames == 3);

	// 지연 0(=브라우저처럼 100ms) / 처리 방식 3 이 있으면 표시
	const std::vector<uint8_t> z = make_gif(16, 16, 2, true, false, 0, 3);
	assert(scan_gif(z.data(), z.size(), gi) && gi.restore_prev);
	assert(gi.delays[0] == 100 && gi.delays[1] == 100); // 1cs = 10ms < 20ms → 100ms

	// 잘린 파일: 온전한 장만 센다
	std::vector<uint8_t> c = make_gif(64, 64, 5);
	c.resize(c.size() - 4);
	assert(scan_gif(c.data(), c.size(), gi));
	assert(gi.frames == 4 && !gi.complete && gi.delays.size() == 4);

	const uint8_t png[] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 0, 0, 0 };
	assert(!scan_gif(png, sizeof(png), gi));
	const std::vector<uint8_t> d = make_gif(64, 64, 0);
	assert(!scan_gif(d.data(), d.size(), gi));
	std::vector<uint8_t> e = make_gif(64, 64, 2);
	e[e.size() - 1] = 0x99;
	assert(scan_gif(e.data(), e.size(), gi) && gi.frames == 2 && !gi.complete);
	assert(!scan_gif(nullptr, 0, gi));
	assert(!scan_gif(a.data(), 12, gi));
}

int main()
{
	test_1080p_kept_sharp();
	test_never_upscale();
	test_downscale_to_drawn_size();
	test_size_invariants();
	test_still_and_too_big();
	test_invalid();
	test_normalize_delay();
	test_frame_at();
	test_seq_loops();
	test_pick_ready_drops_late();
	test_slow_decoder_simulation();
	test_should_pause();
	test_scan_gif();
	std::puts("sherbet_bganim: all tests passed");
	return 0;
}
