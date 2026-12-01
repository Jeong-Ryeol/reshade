/*
 * Copyright (C) 2026 정렬 (Jeong-Ryeol)
 * SPDX-License-Identifier: BSD-3-Clause
 */
// Sherbet 커스텀 배경 — GIF 를 그때그때 푸는 스레드.
//
// stbi_load_gif_from_memory 는 모든 장을 원본 크기로 한 버퍼에 쌓는다(1080p 300장 = 2.4GB).
// 같은 stb 디코더를 한 장씩 불러(stbi__gif_load_next) 크기 규칙(target_size)대로 줄여 kAhead 장까지만 앞서 풀어 둔다.
// 마지막 장 다음엔 디코더를 처음부터 다시 시작한다(반복). 들고 있는 것은 압축된 파일 바이트 + 디코더 캔버스 +
// 앞선 몇 장뿐이라 메모리가 장수와 상관없다.
// stb 내부 함수가 필요해서 이 파일에만 GIF 디코더를 static 으로 한 벌 더 넣는다(다른 곳의 stb 와 안 겹친다).
#include "sherbet_bganim.hpp"
#include <cstring>
#include <fstream>
#include <iterator>
#include <thread>

#pragma warning(push, 0)
#define STB_IMAGE_STATIC
#define STBI_ONLY_GIF
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#pragma warning(pop)
#include <stb_image_resize2.h>

namespace sherbet { namespace bganim {

static void finish(shared &s, status st)
{
	s.state = static_cast<int>(st);
}

// 한 장을 out 크기로. 줄일 때는 면적(상자) 필터 — 가까운 점 고르기처럼 깨지지 않고, 기본 필터보다 덜 번진다.
static void resize_into(const uint8_t *src, int sw, int sh, std::vector<uint8_t> &dst, int dw, int dh)
{
	dst.resize(static_cast<size_t>(frame_bytes(dw, dh)));
	if (sw == dw && sh == dh)
		std::memcpy(dst.data(), src, dst.size());
	else
		stbir_resize(src, sw, sh, 0, dst.data(), dw, dh, 0, STBIR_RGBA, STBIR_TYPE_UINT8, STBIR_EDGE_CLAMP, STBIR_FILTER_BOX);
}

struct decoder
{
	stbi__context ctx;
	std::unique_ptr<stbi__gif> g;
	std::vector<uint8_t> prev1, prev2; // 처리 방식 3(이전 장면으로 되돌리기)용 — 그런 장이 있을 때만 쓴다
	int index = 0;

	void open(const std::string &data)
	{
		close();
		stbi__start_mem(&ctx, reinterpret_cast<const stbi_uc *>(data.data()), static_cast<int>(data.size()));
		g.reset(new stbi__gif());
		std::memset(g.get(), 0, sizeof(stbi__gif));
		prev1.clear();
		prev2.clear();
		index = 0;
	}
	void close()
	{
		if (g != nullptr)
		{
			STBI_FREE(g->out);
			STBI_FREE(g->history);
			STBI_FREE(g->background);
			g.reset();
		}
	}
	// 다음 장(캔버스 전체 RGBA). 끝·오류면 nullptr.
	const stbi_uc *next(bool keep_prev)
	{
		int comp = 0;
		stbi_uc *const u = stbi__gif_load_next(&ctx, g.get(), &comp, 4, (keep_prev && index >= 2) ? prev2.data() : nullptr);
		if (u == nullptr || u == reinterpret_cast<stbi_uc *>(&ctx))
			return nullptr;
		if (keep_prev)
		{
			const size_t canvas = static_cast<size_t>(g->w) * static_cast<size_t>(g->h) * 4u;
			prev2.swap(prev1);
			prev1.assign(u, u + canvas);
		}
		++index;
		return u;
	}
	~decoder() { close(); }
};

// 메뉴가 닫혀 있거나(게임 중에 CPU 를 쓰지 않는다) 앞서 풀어 둔 장이 꽉 찼으면 기다린다. 취소면 false.
static bool wait_turn(shared &s)
{
	for (;;)
	{
		if (s.cancel)
			return false;
		if (should_pause(steady_ms(), s.last_draw_ms))
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(30));
			continue;
		}
		{
			std::lock_guard<std::mutex> lock(s.lock);
			if (s.ring.size() < static_cast<size_t>(kAhead))
				return true;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(4));
	}
}

static void run(std::shared_ptr<shared> s, std::filesystem::path path, float draw_w, float draw_h)
{
	std::string data; // 압축된 파일 바이트 — 반복할 때마다 여기서 다시 푼다
	{
		std::ifstream file(path, std::ios::binary);
		if (file)
			data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	}
	gif_info info;
	if (data.empty() || data.size() > 0x7FFFFFFF || !scan_gif(reinterpret_cast<const uint8_t *>(data.data()), data.size(), info))
		return finish(*s, status::failed);

	const plan pl = make_plan(info.w, info.h, info.frames, draw_w, draw_h);
	{
		std::lock_guard<std::mutex> lock(s->lock);
		s->pl = pl;
		s->w = pl.out_w;
		s->h = pl.out_h;
		s->src_w = info.w;
		s->src_h = info.h;
		s->delays = pl.animate ? info.delays : std::vector<uint32_t>(1, info.delays.empty() ? kDefaultDelayMs : info.delays[0]);
	}
	const bool keep_prev = pl.animate && info.restore_prev;

	decoder dec;
	uint64_t seq = 0;
	bool delivered_any = false;
	int64_t last_delivery_ms = steady_ms();
	for (uint32_t pass = 0; !s->cancel; ++pass)
	{
		dec.open(data);
		bool error = false;
		for (int i = 0; i < info.frames; ++i)
		{
			if (!wait_turn(*s))
				return;
			const stbi_uc *const u = dec.next(keep_prev);
			if (u == nullptr)
			{
				error = true;
				break;
			}
			++s->decoded;
			// 화면이 이미 지나간 장은 줄여 넘기지 않는다(풀기는 했다 — 다음 장이 이 장 위에 그려진다).
			const int64_t now = steady_ms();
			if (!pl.animate || worth_delivering(seq, s->target_seq.load(), now - last_delivery_ms, info.delays[static_cast<size_t>(i)]))
			{
				last_delivery_ms = now;
				ready_frame f;
				f.seq = seq;
				resize_into(u, dec.g->w, dec.g->h, f.px, pl.out_w, pl.out_h);
				std::lock_guard<std::mutex> lock(s->lock);
				if (s->cancel)
					return;
				s->ring.push_back(std::move(f));
				if (!delivered_any)
					finish(*s, !pl.animate ? (pl.too_big ? status::fallback : status::still) : status::playing);
				delivered_any = true;
			}
			else
			{
				++s->dropped;
			}
			++seq;
			if (!pl.animate)
				return; // 첫 장면만 — 그대로 둔다
		}
		if (error)
		{
			if (!delivered_any)
				return finish(*s, status::failed);
			// 중간이 깨졌다 — 예전처럼 첫 장면만 멈춘 그림으로. 처음부터 한 장만 다시 푼다.
			dec.open(data);
			const stbi_uc *const u = dec.next(false);
			std::lock_guard<std::mutex> lock(s->lock);
			if (s->cancel)
				return;
			s->ring.clear();
			s->delays.resize(1);
			if (u != nullptr)
			{
				ready_frame f;
				f.seq = 0;
				resize_into(u, dec.g->w, dec.g->h, f.px, pl.out_w, pl.out_h);
				s->ring.push_back(std::move(f));
			}
			return finish(*s, status::fallback);
		}
		++s->loops; // 끝까지 왔다 — 처음부터 다시(화면이 한 바퀴 넘게 앞서 있으면 그 바퀴로 건너뛴다)
		seq = next_loop_seq(seq, s->target_seq.load(), static_cast<size_t>(info.frames));
	}
}

std::shared_ptr<shared> start(const std::filesystem::path &path, const std::string &file, float draw_w, float draw_h)
{
	const auto s = std::make_shared<shared>();
	s->file = file;
	s->last_draw_ms = steady_ms();
	// 풀기 스레드는 s 를 같이 쥔다. 놓을 때는 cancel 만 세운다 — 렌더 스레드가 join 으로 기다리지 않는다.
	std::thread(run, s, path, draw_w, draw_h).detach();
	return s;
}

} }
