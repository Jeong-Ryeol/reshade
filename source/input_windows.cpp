/*
 * Copyright (C) 2014 Patrick Mours
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "input.hpp"
#include "sherbet_ime.hpp"
#include "sherbet_phone.hpp"
#include "dll_log.hpp"
#include "hook_manager.hpp"
#include <atomic>
#include <shared_mutex>
#include <unordered_map>
#include <cstring> // std::memset
#include <algorithm> // std::any_of, std::copy_n, std::max_element
#include <Windows.h>
// SHERBET: 한글 IME 처리(ImmGetVirtualKey / ImmGetCompositionStringW).
// imm32 는 MSVC 기본 링크 목록에 없다 — vcxproj 를 32/64 양쪽 다 고치는 대신 여기서 붙인다.
#include <imm.h>
#pragma comment(lib, "imm32.lib")

extern bool is_uwp_app();

extern HANDLE g_exit_event;
static std::shared_mutex s_windows_mutex;
static std::unordered_map<HWND, unsigned int> s_raw_input_windows;
static std::unordered_map<HWND, std::weak_ptr<reshade::input>> s_windows;
static RECT  s_last_clip_cursor = {};
static POINT s_last_cursor_position = {};
static std::atomic<bool> s_block_mouse = false;
static std::atomic<bool> s_block_keyboard = false;
static std::atomic<bool> s_block_cursor_warping = false;

extern "C" BOOL WINAPI HookClipCursor(const RECT *lpRect);
extern "C" auto WINAPI HookGetKeyState(int vKey) -> SHORT;
extern "C" auto WINAPI HookGetAsyncKeyState(int vKey) -> SHORT;

static_assert(
	reshade::input::key_button_left == VK_LBUTTON &&
	reshade::input::key_button_right == VK_RBUTTON &&
	reshade::input::key_button_middle == VK_MBUTTON &&
	reshade::input::key_button_xbutton1 == VK_XBUTTON1 &&
	reshade::input::key_button_xbutton2 == VK_XBUTTON2 &&
	reshade::input::key_ctrl == VK_CONTROL &&
	reshade::input::key_left_ctrl == VK_LCONTROL &&
	reshade::input::key_right_ctrl == VK_RCONTROL &&
	reshade::input::key_shift == VK_SHIFT &&
	reshade::input::key_left_shift == VK_LSHIFT &&
	reshade::input::key_right_shift == VK_RSHIFT &&
	reshade::input::key_alt == VK_MENU &&
	reshade::input::key_left_alt == VK_LMENU &&
	reshade::input::key_right_alt == VK_RMENU);

bool reshade::input::is_keyboard_layout_german()
{
	return LOBYTE(GetKeyboardLayout(0)) == LANG_GERMAN;
}

void reshade::input::register_window_with_raw_input(window_handle window, bool no_legacy_keyboard, bool no_legacy_mouse)
{
	if (is_uwp_app()) // UWP apps never use legacy input messages
		no_legacy_keyboard = no_legacy_mouse = true;

	assert(window != nullptr);

	const std::unique_lock<std::shared_mutex> lock(s_windows_mutex);

	const auto flags = (no_legacy_keyboard ? 0x1u : 0u) | (no_legacy_mouse ? 0x2u : 0u);
	const auto insert = s_raw_input_windows.emplace(static_cast<HWND>(window), flags);

	if (!insert.second) insert.first->second |= flags;
}

std::shared_ptr<reshade::input> reshade::input::register_window(window_handle window)
{
	assert(window != nullptr);

	DWORD process_id = 0;
	GetWindowThreadProcessId(static_cast<HWND>(window), &process_id);
	if (process_id != GetCurrentProcessId())
	{
		reshade::log::message(reshade::log::level::warning, "Cannot capture input for window %p created by a different process (%lu).", window, process_id);
		return nullptr;
	}

	const std::unique_lock<std::shared_mutex> lock(s_windows_mutex);

	const auto insert = s_windows.emplace(static_cast<HWND>(window), std::weak_ptr<input>());

	if (insert.second || insert.first->second.expired())
	{
#if RESHADE_VERBOSE_LOG
		reshade::log::message(reshade::log::level::debug, "Starting input capture for window %p.", window);
#endif

		const auto instance = std::make_shared<input>(window);
		insert.first->second = instance;

		return instance;
	}
	else
	{
		return insert.first->second.lock();
	}
}

// SHERBET: 한글/일본어 IME 가 켜져 있으면 Windows 는 실제 키 대신 VK_PROCESSKEY 를 보낸다.
// 그대로 두면 _keys['V'] 가 영영 안 켜져서 **한글 상태에서는 Ctrl+V 가 안 먹는다**
// (영문 상태에서만 붙여넣기가 되던 증상). ImmGetVirtualKey 로 원래 가상키를 되찾는다.
// ⚠️ keydown 과 keyup 을 **둘 다** 거쳐야 한다. 한쪽만 고치면 키가 눌린 채로 남는다.
static WPARAM sherbet_resolve_ime_vk(WPARAM vk, HWND hwnd)
{
	if (vk != VK_PROCESSKEY || hwnd == nullptr)
		return vk;
	const UINT real_vk = ImmGetVirtualKey(hwnd);
	return (real_vk != 0 && real_vk != VK_PROCESSKEY && real_vk < 0xFF) ? real_vk : vk;
}

// SHERBET: 입력기가 **조합 중에 먹은** 편집 키는 오버레이(ImGui)에 넘기지 않는다.
// 한글 '비' 를 조합하던 중 백스페이스를 누르면 입력기는 '비'→'ㅂ' 으로 지우는데, 위에서 실제 키로
// 되돌린 백스페이스가 ImGui 에도 가서 입력칸 앞 글자를 **하나 더** 지웠다(사이드공지 닉네임 칸 실측).
// 편집·이동 키는 입력기가 안 먹었을 땐 원래 키로 온다 — 먹은 것만 VK_PROCESSKEY 로 남겨 ImGui 가 모르게 한다.
// ⚠️ 키밀림 방지(sherbet_ime_key)는 계속 실제 키로 본다 — 조합 중 Enter 로 채팅을 끝내도 영문으로 돌아가야 한다.
static WPARAM sherbet_overlay_vk(WPARAM raw_vk, WPARAM resolved_vk)
{
	if (raw_vk != VK_PROCESSKEY)
		return resolved_vk;
	switch (resolved_vk)
	{
	case VK_BACK: case VK_DELETE: case VK_RETURN: case VK_ESCAPE: case VK_TAB:
	case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_HOME: case VK_END:
		return VK_PROCESSKEY;
	default:
		return resolved_vk;
	}
}

// SHERBET: 한글 키밀림 방지(sherbet_ime.hpp) — 게임 창 입력기를 한글/영문으로 바꾸고, 바뀐 뒤 상태를 돌려준다.
// -1 = 입력기가 없는 창(게임이 떼어 둔 경우), 0 = 영문, 1 = 한글. korean 이 -1 이면 한/영은 그대로 두고 읽는다
// (전자 모드만은 꺼 둔다 — 아래 주석).
// ⚠️ 창 스레드(메시지 훅 안)에서만 부른다. 입력기 컨텍스트는 그 창을 만든 스레드에 묶여 있어
//    렌더 스레드(present)에서 바꾸면 먹지 않는다.
static int sherbet_ime_switch(HWND hwnd, int korean)
{
	if (const HWND focus = GetFocus(); focus != nullptr)
		hwnd = focus;
	const HIMC himc = ImmGetContext(hwnd);
	if (himc == nullptr)
		return -1;
	if (korean == 1 && !ImmGetOpenStatus(himc))
		ImmSetOpenStatus(himc, TRUE);
	DWORD conv = 0, sentence = 0;
	int mode = -1;
	if (ImmGetConversionStatus(himc, &conv, &sentence))
	{
		// ⚠️ 전자(전각) 모드는 읽기만 하는 호출에서도 끈다. 전자 모드면 파이브엠 채팅에 일반 글자와
		//    전각 글자가 **둘 다** 들어가 스페이스가 두 칸('　' 포함), '+' 가 '+＋' 로 찍힌다(실측).
		//    Alt+= 한 번이면 켜지고, 한/영을 바꿔도 그대로 남아 있어서 한번 걸리면 계속 간다.
		//    채팅에서 전각 문자를 쓸 일은 없으니 보이는 대로 끈다(Alt 를 뗄 때도 여기서 읽는다).
		DWORD want = conv & ~static_cast<DWORD>(IME_CMODE_FULLSHAPE);
		if (korean == 1)
			want |= IME_CMODE_NATIVE;
		else if (korean == 0)
			want &= ~static_cast<DWORD>(IME_CMODE_NATIVE);
		if (want != conv && ImmSetConversionStatus(himc, want, sentence))
			conv = want;
		mode = (ImmGetOpenStatus(himc) && (conv & IME_CMODE_NATIVE) != 0) ? 1 : 0;
	}
	ImmReleaseContext(hwnd, himc);
	return mode;
}

// SHERBET: 시험판 전용 기록(/DSHERBET_IME_TRACE=1 — 배포 빌드에는 들어가지 않는다). 입력기를 언제 바꿨고 게임 중에
// 어떤 키가 입력기에 먹혔는지 ReShade.log 에 남긴다. 이 기능은 게임 안에서만 재현돼서, 추측 대신 이 기록을 보고 고친다.
// ⚠️ 채팅에 친 내용은 남기지 않는다 — 채팅이 열려 있는 동안의 글자 키와 글자는 적지 않는다.
#ifdef SHERBET_IME_TRACE
#define SHERBET_IME_LOG(...) reshade::log::message(reshade::log::level::info, "[ime] " __VA_ARGS__)
#else
#define SHERBET_IME_LOG(...) ((void)0)
#endif

#ifdef SHERBET_IME_TRACE
// 입력기 컨텍스트가 답하는 값 그대로(맨 위 비트 = 열림, 나머지 = 변환 모드). 컨텍스트가 없으면 FFFFFFFF.
static unsigned int sherbet_ime_raw(HWND hwnd)
{
	if (const HWND focus = GetFocus(); focus != nullptr)
		hwnd = focus;
	const HIMC himc = ImmGetContext(hwnd);
	if (himc == nullptr)
		return 0xFFFFFFFFu;
	DWORD conv = 0, sentence = 0;
	ImmGetConversionStatus(himc, &conv, &sentence);
	const unsigned int raw = (ImmGetOpenStatus(himc) ? 0x80000000u : 0u) | (conv & 0x7FFFFFFFu);
	ImmReleaseContext(hwnd, himc);
	return raw;
}
#endif

// SHERBET: 채팅을 열기 전에 조합된 글자(sherbet_ime.hpp 의 stale) — 입력기에 조합 중인 글자가 있으면 버린다.
// 조합이 없으면 입력기를 건드리지 않는다.
// ⚠️ 창 스레드에서, **키 메시지 밖(프레임 신호)에서만** 부른다. 입력기가 먹은 키를 처리하는 도중에 버리면 입력기가
//    그 뒤로 키를 먹기만 하고 글자를 내놓지 않는다(sherbet_ime.hpp 의 stale 주석).
static void sherbet_ime_drop_composition(HWND hwnd)
{
	if (const HWND focus = GetFocus(); focus != nullptr)
		hwnd = focus;
	const HIMC himc = ImmGetContext(hwnd);
	if (himc == nullptr)
		return;
	if (const LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0); bytes > 0)
	{
		[[maybe_unused]] const BOOL ok = ImmNotifyIME(himc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
		SHERBET_IME_LOG("drop composing bytes=%ld ok=%d left=%ld", bytes, ok, ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0));
	}
	ImmReleaseContext(hwnd, himc);
}

// SHERBET: 게임 중인데 입력기가 실제로는 한글일 때(sherbet_ime.hpp 의 stuck) 영문으로 되돌린다.
// 이때 이 창의 입력기 컨텍스트는 이미 '영문' 이라고 답해서 sherbet_ime_switch(0) 은 아무것도 안 한다. 여기서는 그 값을
// 믿지 않는다: 조합 중인 글자를 버리고, 한글→영문으로 **실제로 한 번** 바꾸고, 입력기를 닫는다(윈도우가 한글 입력기의
// 한/영 단축키를 처리하는 것과 같은 모양 — 영문이면 닫힘). 채팅을 열 때는 sherbet_ime_switch(1) 이 다시 연다.
// ⚠️ 창 스레드에서, 키 메시지 밖(프레임 신호)에서만 부른다.
static void sherbet_ime_force_english(HWND hwnd)
{
	if (const HWND focus = GetFocus(); focus != nullptr)
		hwnd = focus;
	const HIMC himc = ImmGetContext(hwnd);
	if (himc == nullptr)
		return;
	if (ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0) > 0)
		ImmNotifyIME(himc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
	DWORD conv = 0, sentence = 0;
	if (ImmGetConversionStatus(himc, &conv, &sentence))
	{
		const DWORD english = conv & ~static_cast<DWORD>(IME_CMODE_NATIVE | IME_CMODE_FULLSHAPE);
		ImmSetConversionStatus(himc, english | IME_CMODE_NATIVE, sentence);
		ImmSetConversionStatus(himc, english, sentence);
	}
	if (ImmGetOpenStatus(himc))
		ImmSetOpenStatus(himc, FALSE);
	ImmReleaseContext(hwnd, himc);
}

// SHERBET: 게임 중인가 — 마우스 커서가 숨겨져 있다. 파이브엠은 커서를 쓰는 창(휴대폰·메뉴)을 띄울 때 ShowCursor 로 커서를 켠다.
static bool sherbet_cursor_hidden()
{
	CURSORINFO ci = { sizeof(ci) };
	return GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) == 0;
}

// SHERBET: 그 키가 지금 실제로 눌려 있는가(sherbet_ime.hpp 의 resync_modifier 가 쓴다). 메시지로 따라간 상태는 다른 창에
// 가 있는 동안 뗀 키를 놓친다. 리쉐이드가 걸어 둔 훅을 거치지 않고 원래 함수를 부른다 — 훅은 우리 메뉴가 입력을 막는
// 동안 '안 눌림' 이라고 답한다.
static bool sherbet_key_really_down(int vk)
{
	static const auto GetAsyncKeyState_trampoline = reshade::hooks::is_hooked(GetAsyncKeyState) ? reshade::hooks::call(HookGetAsyncKeyState, GetAsyncKeyState) : GetAsyncKeyState;
	return (GetAsyncKeyState_trampoline(vk) & 0x8000) != 0;
}

// SHERBET: 한글 확정 글자가 메시지 큐를 안 거치고 창 프로시저로 **바로 전달**되는 경우를 잡는다.
// 실측(테스트 창으로 오버레이가 키보드를 잡은 상태 흉내): 글자를 이어 치다 확정되면 WM_IME_COMPOSITION(결과)이
// 큐로 오지만, **스페이스·Enter 로 확정**하면 SendMessage 로 창 프로시저에 바로 간다. 보통은 DefWindowProc 가
// 그걸 WM_IME_CHAR → WM_CHAR 로 다시 큐에 넣어 주는데, 파이브엠은 IME 메시지를 게임 쪽에서 막아 그 과정이
// 없다 — '141정렬' 을 치고 스페이스를 누르면 '렬' 이 사라졌다. GetMessage 훅으로는 바로 전달된 메시지를
// 볼 수 없으므로 창 스레드에 WH_CALLWNDPROC 훅을 하나 건다(같은 프로세스 스레드 훅, 전역 훅 아님).
static LRESULT CALLBACK sherbet_ime_callwnd(int code, WPARAM wparam, LPARAM lparam)
{
	if (code == HC_ACTION)
	{
		const CWPSTRUCT *const cwp = reinterpret_cast<const CWPSTRUCT *>(lparam);
		if (cwp != nullptr && cwp->message == WM_IME_COMPOSITION && (cwp->lParam & GCS_RESULTSTR) != 0)
			reshade::input::sherbet_on_sent_ime_result(cwp->hwnd, static_cast<intptr_t>(cwp->lParam));
	}
	return CallNextHookEx(nullptr, code, wparam, lparam);
}

void reshade::input::sherbet_ime_kick_if_pending()
{
	static const UINT kick = RegisterWindowMessageW(L"SherbetImeKick");
	if (kick == 0 || _window == nullptr)
		return;
	const bool pending =
		_sherbet_ime_korean_requested.load(std::memory_order_relaxed) ||
		_sherbet_ime_restore_requested.load(std::memory_order_relaxed) ||
		((_sherbet_ime_english_requested.load(std::memory_order_relaxed) || _sherbet_ime_tick_wanted.load(std::memory_order_relaxed)) &&
			_sherbet_ime_enabled.load(std::memory_order_relaxed));
	if (pending)
		PostMessageW(static_cast<HWND>(_window), kick, 0, 0);
}

void reshade::input::sherbet_on_sent_ime_result(void *hwnd_ptr, intptr_t lparam)
{
	const HWND hwnd = static_cast<HWND>(hwnd_ptr);
	std::shared_ptr<input> target;
	{
		// ⚠️ 게임 창 자신에게 온 것만. DefWindowProc 가 같은 메시지를 입력기 기본 창(IME 창)에도 다시 보내서
		//    부모/소유자로 찾아 올라가면 한 글자가 세 번 들어간다(테스트 창 실측: '렬렬렬').
		const std::shared_lock<std::shared_mutex> lock(s_windows_mutex);
		if (const auto it = s_windows.find(hwnd); it != s_windows.end())
			target = it->second.lock();
	}
	if (target == nullptr || (lparam & GCS_RESULTSTR) == 0)
		return;
	const std::unique_lock<std::recursive_mutex> input_lock(target->_mutex);
	if (!target->is_blocking_keyboard_input())
		return; // 오버레이가 키보드를 안 잡고 있으면 게임(채팅) 것이다
	if (const HIMC himc = ImmGetContext(hwnd); himc != nullptr)
	{
		if (const LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, nullptr, 0); bytes > 0)
		{
			std::wstring result(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
			ImmGetCompositionStringW(himc, GCS_RESULTSTR, result.data(), static_cast<DWORD>(bytes));
			target->_text_input += result;
			target->_sherbet_sent_result += result; // 게임이 DefWindowProc 로 넘겨 WM_CHAR 로 또 오면 거른다
		}
		ImmReleaseContext(hwnd, himc);
	}
	target->_text_composition.clear();
}

bool reshade::input::handle_window_message(const void *message_data)
{
	assert(message_data != nullptr);

	MSG details = *static_cast<const MSG *>(message_data);

	bool is_mouse_message = details.message >= WM_MOUSEFIRST && details.message <= WM_MOUSELAST;
	bool is_keyboard_message = details.message >= WM_KEYFIRST && details.message <= WM_KEYLAST;

	// SHERBET: IME(한글) 메시지는 WM_KEYFIRST~WM_KEYLAST(0x0100~0x0109) **범위 밖**이다
	// (WM_IME_COMPOSITION 0x010F, WM_IME_CHAR 0x0286). 그래서 예전에는 바로 아래에서
	// 통째로 버려졌고, 조합이 끝난 한글이 _text_input 에 들어갈 길이 없었다 — 오버레이
	// 입력칸에 영문만 써지던 원인. 키보드 메시지로 취급해 아래 스위치까지 보낸다
	// (오버레이가 키보드를 잡고 있을 때 게임으로 새지 않게 차단 규칙도 같이 적용된다).
	if (details.message == WM_IME_STARTCOMPOSITION || details.message == WM_IME_COMPOSITION ||
		details.message == WM_IME_ENDCOMPOSITION || details.message == WM_IME_CHAR)
		is_keyboard_message = true;

	// SHERBET: 입력기 요청 처리 신호(sherbet_ime_kick_if_pending). 아래에서 요청을 처리하고 삼킨다.
	static const UINT s_sherbet_kick = RegisterWindowMessageW(L"SherbetImeKick");
	const bool sherbet_kick = s_sherbet_kick != 0 && details.message == s_sherbet_kick;
	// SHERBET: 자판 전환 요청(왼쪽 Alt+Shift·Win+Space) — 게임이 처리해 자판이 바뀐 뒤 영문으로 돌린다(아래).
	const bool sherbet_lang = details.message == WM_INPUTLANGCHANGEREQUEST;

	// Ignore messages that are not related to mouse or keyboard input
	if (details.message != WM_INPUT && !is_mouse_message && !is_keyboard_message && !sherbet_kick && !sherbet_lang)
		return false;

	// Guard access to windows list against race conditions
	std::unique_lock<std::shared_mutex> lock(s_windows_mutex);

	// Remove any expired entry from the list
	for (auto it = s_windows.begin(); it != s_windows.end();)
		if (it->second.expired())
			it = s_windows.erase(it);
		else
			++it;

	// Look up the window in the list of known input windows
	auto input_window = s_windows.find(details.hwnd);
	const auto raw_input_window = s_raw_input_windows.find(details.hwnd);

	if (input_window == s_windows.end())
	{
		// Walk through the window chain and until an known window is found
		EnumChildWindows(details.hwnd, [](HWND hwnd, LPARAM lparam) -> BOOL {
			auto &input_window = *reinterpret_cast<decltype(s_windows)::iterator *>(lparam);
			// Return true to continue enumeration
			return (input_window = s_windows.find(hwnd)) == s_windows.end();
		}, reinterpret_cast<LPARAM>(&input_window));
	}
	if (input_window == s_windows.end())
	{
		// Some applications handle input in a child window to the main render window
		if (const HWND parent = GetParent(details.hwnd); parent != NULL)
			input_window = s_windows.find(parent);
	}

	if (input_window == s_windows.end() && raw_input_window != s_raw_input_windows.end())
	{
		// Reroute this raw input message to the window with the most rendering
		input_window = std::max_element(s_windows.begin(), s_windows.end(),
			[](auto lhs, auto rhs) { return lhs.second.lock()->_frame_count < rhs.second.lock()->_frame_count; });
	}

	if (input_window == s_windows.end())
		return false;

	const std::shared_ptr<input> input = input_window->second.lock();
	// It may happen that the input was destroyed between the removal of expired entries above and here, so need to abort in this case
	if (input == nullptr)
		return false;

	// At this point we have a shared pointer to the input object and no longer reference any memory from the windows list, so can release the lock
	lock.unlock();

	// Calculate window client mouse position
	ScreenToClient(static_cast<HWND>(input->_window), &details.pt);

	// Prevent input threads from modifying input while it is accessed elsewhere
	const std::unique_lock<std::recursive_mutex> input_lock(input->_mutex);

	// SHERBET: 한글 키밀림 방지 — 키를 누르거나 뗄 때마다 sherbet_ime.hpp 로 판단해 입력기를 바꾼다.
	// raw input 과 WM_KEY* 가 둘 다 와도 판단이 멱등이라 두 번 불려도 결과가 같다.
	// ⚠️ **게임 창을 가진 스레드에서만** 판단한다. 다른 스레드(raw input 을 따로 받는 창 등)에서 읽은
	//    입력기는 다른 컨텍스트라 값이 다르다 — 첫 테스트에서 표시가 영문↔한글로 빠르게 깜빡인 원인으로 본다.
	// ⚠️ 입력기 API 는 바꿀 때와 reads_ime() 키(T·Enter·Esc·한/영)에서만 부른다. 무빙 키마다 부르면
	//    그 호출이 게임 메시지 처리를 붙잡는다(래피드 트리거처럼 빠른 입력일수록 많이).
	// SHERBET: 바로 전달되는 한글 확정 글자를 잡는 스레드 훅(sherbet_ime_callwnd) — 게임 창 스레드에 한 번만 건다.
	{
		static thread_local HHOOK s_sherbet_ime_hook = nullptr;
		if (s_sherbet_ime_hook == nullptr && GetWindowThreadProcessId(static_cast<HWND>(input->_window), nullptr) == GetCurrentThreadId())
			s_sherbet_ime_hook = SetWindowsHookExW(WH_CALLWNDPROC, sherbet_ime_callwnd, nullptr, GetCurrentThreadId());
	}
	const bool sherbet_ime_thread = input->_sherbet_ime_enabled.load(std::memory_order_relaxed) &&
		GetWindowThreadProcessId(static_cast<HWND>(input->_window), nullptr) == GetCurrentThreadId();
	const auto sherbet_ime_apply = [&](int want) {
#ifdef SHERBET_IME_TRACE
		const unsigned int raw_before = sherbet_ime_raw(details.hwnd);
#endif
		const int mode = sherbet_ime_switch(details.hwnd, want);
		if (mode >= 0) // -1(입력기 없는 창)로 덮지 않는다
			input->_sherbet_ime_mode.store(mode, std::memory_order_relaxed);
		SHERBET_IME_LOG("apply want=%d mode=%d raw=%08X->%08X msg=%04X", want, mode, raw_before, sherbet_ime_raw(details.hwnd), details.message);
	};
	const auto sherbet_ime_key = [&](UINT vk, bool key_up) {
		// SHERBET: 휴대폰 커서(sherbet_phone.hpp) — 채팅이 열려 있다고 보는 중인지를 따로 따라간다. 키밀림 방지가
		// 꺼져 있어도 돈다(그래서 아래 조기 반환보다 위다). 우리 메뉴가 키보드를 잡고 있을 때 누른 키는 게임에 안 가므로 안 센다.
		if (!key_up && input->_sherbet_phone_enabled.load(std::memory_order_relaxed) && !input->is_blocking_keyboard_input() &&
			GetWindowThreadProcessId(static_cast<HWND>(input->_window), nullptr) == GetCurrentThreadId())
		{
			sherbet::ime::chat_keys phone_keys;
			for (int i = 0; i < sherbet::ime::kMaxChatKeys; ++i)
				phone_keys.k[i] = input->_sherbet_ime_chat_vks[i].load(std::memory_order_relaxed);
			input->_sherbet_phone_chat_open.store(
				sherbet::phone::chat_after_key(input->_sherbet_phone_chat_open.load(std::memory_order_relaxed), phone_keys, vk), std::memory_order_relaxed);
		}
		if (!sherbet_ime_thread)
			return;
		const bool blocking = input->is_blocking_keyboard_input();
		const bool was_chat_open = input->_sherbet_ime_chat_open;
		const bool was_closing_key_held = input->_sherbet_ime_english_on_release; // Enter·Esc 를 누르고 아직 안 뗐다
		sherbet::ime::chat_keys chat_keys;
		static_assert(sherbet::ime::kMaxChatKeys == reshade::input::kSherbetImeMaxChatKeys, "chat key count mismatch");
		for (int i = 0; i < sherbet::ime::kMaxChatKeys; ++i)
			chat_keys.k[i] = input->_sherbet_ime_chat_vks[i].load(std::memory_order_relaxed);
		// 귓속말 옵션을 껐으면 하던 귓속말 판정도 버린다 — 안 그러면 Enter 가 계속 한글로 남는다.
		sherbet::ime::state st { input->_sherbet_ime_chat_open, input->_sherbet_ime_english_on_release,
			input->_sherbet_ime_shift_down, input->_sherbet_ime_alt_down, input->_sherbet_ime_alt_shift,
			input->_sherbet_ime_whisper && input->_sherbet_ime_whisper_on.load(std::memory_order_relaxed) };
		// Shift·Alt 를 누를 때 상대 키가 실제로 눌려 있는지 다시 본다 — Alt+Tab 으로 나갔다 오면 Alt 가 눌린 채로 남는다.
		if (!key_up && (vk == VK_SHIFT || vk == VK_MENU))
			sherbet::ime::resync_modifier(st, vk, sherbet_key_really_down(vk == VK_SHIFT ? VK_MENU : VK_SHIFT));
		const sherbet::ime::action act = key_up
			? sherbet::ime::on_key_up(st, true, vk, blocking)
			: sherbet::ime::on_key_down(st, true, input->_sherbet_ime_korean_on_chat.load(std::memory_order_relaxed), chat_keys, vk, blocking,
				!blocking && input->_sherbet_ime_english_requested.exchange(false, std::memory_order_relaxed));
		input->_sherbet_ime_chat_open = st.chat_open;
		input->_sherbet_ime_english_on_release = st.english_on_release;
		input->_sherbet_ime_shift_down = st.shift_down;
		input->_sherbet_ime_alt_down = st.alt_down;
		input->_sherbet_ime_alt_shift = st.alt_shift;
		input->_sherbet_ime_whisper = st.whisper;
		input->_sherbet_ime_whisper_active.store(st.whisper, std::memory_order_relaxed);
		{
			// 채팅을 게임 중에 막 열었으면 그 전에 조합된 글자를 버리기 시작한다(sherbet_ime.hpp 의 stale).
			// ⚠️ 여기서는 상태만 바꾼다. 버리는 것은 아래 프레임 신호에서 한다 — 입력기가 먹은 키를 판단하는 이 자리에서
			//    버리면 입력기가 망가진다.
			// 한/영을 직접 눌러 둔 뒤면(커서 없이 치는 휴대폰 입력칸) 안 버린다 — 아래 stuck_reset 이 지우기 전의 값을 본다.
			const bool gameplay = !was_chat_open && st.chat_open &&
				sherbet::ime::stale_in_game(sherbet_cursor_hidden(), was_closing_key_held, input->_sherbet_ime_stuck.manual);
			sherbet::ime::stale_on_key(input->_sherbet_ime_stale, was_chat_open, st.chat_open, gameplay, vk, key_up);
			// 게임 중인데 입력기가 한글이다(sherbet_ime.hpp 의 stuck) — 게임 중에 누른 글자 키가 입력기에 먹혔으면
			// 다음 프레임 신호에서 영문으로 되돌린다. 입력기를 우리가 바꾸는 키면 처음부터 다시 센다.
			const bool eaten = !key_up && details.wParam == VK_PROCESSKEY;
			if (act != sherbet::ime::action::none)
				sherbet::ime::stuck_reset(input->_sherbet_ime_stuck);
			else if (!key_up && !blocking && !was_chat_open && !st.chat_open)
				sherbet::ime::stuck_on_key_down(input->_sherbet_ime_stuck, vk, eaten, eaten && sherbet_cursor_hidden(), static_cast<double>(GetTickCount64()) / 1000.0);
			input->_sherbet_ime_tick_wanted.store(sherbet::ime::stale_running(input->_sherbet_ime_stale) || input->_sherbet_ime_stuck.pending, std::memory_order_relaxed);
#ifdef SHERBET_IME_TRACE
			if (was_chat_open != st.chat_open || act != sherbet::ime::action::none ||
				vk == sherbet::ime::kVkReturn || vk == sherbet::ime::kVkEscape || vk == sherbet::ime::kVkHangul || vk == sherbet::ime::kVkMenu || vk == sherbet::ime::kVkRMenu)
			{
				SHERBET_IME_LOG("key vk=%u %s chat=%d->%d act=%d eaten=%d cursor_hidden=%d closing_held=%d", vk, key_up ? "up" : "down", was_chat_open, st.chat_open,
					static_cast<int>(act), eaten, sherbet_cursor_hidden(), was_closing_key_held);
			}
			else if (eaten && !blocking && !st.chat_open)
			{
				// 게임 중인데 키가 입력기에 먹혔다. 되돌리기를 건 때는 매번, 아니면 2초에 한 번만 적는다.
				static ULONGLONG s_last_eaten = 0;
				if (const ULONGLONG now = GetTickCount64(); input->_sherbet_ime_stuck.pending || now - s_last_eaten >= 2000)
				{
					s_last_eaten = now;
					SHERBET_IME_LOG("eaten in game vk=%u cursor_hidden=%d manual=%d tries=%d pending=%d raw=%08X", vk, sherbet_cursor_hidden(),
						input->_sherbet_ime_stuck.manual, input->_sherbet_ime_stuck.tries, input->_sherbet_ime_stuck.pending, sherbet_ime_raw(details.hwnd));
				}
			}
#endif
		}
		const int want = act == sherbet::ime::action::to_korean ? 1 : act == sherbet::ime::action::to_english ? 0 : -1;
		if (want >= 0 || (key_up && sherbet::ime::reads_ime(vk, chat_keys)))
			sherbet_ime_apply(want);
	};
	// SHERBET: 귓속말 — 채팅이 열린 채 정해 둔 귓속말 버튼 자리를 눌렀으면, 그 뒤로는 Enter 에도 한글 그대로다
	// (sherbet_ime.hpp 의 on_click). 왼쪽 버튼이 raw input 과 WM_LBUTTONDOWN 양쪽으로 와도 판단이 멱등이다.
	// 누른 자리는 게임 창 좌표로 받는다. 영역은 화면 비율이라 창 크기로 나눠 비교한다.
	const auto sherbet_ime_click = [&](POINT at) {
		if (!sherbet_ime_thread || !input->_sherbet_ime_whisper_on.load(std::memory_order_relaxed))
			return;
		RECT rc;
		if (!GetClientRect(static_cast<HWND>(input->_window), &rc) || rc.right <= 0 || rc.bottom <= 0)
			return;
		const float nx = static_cast<float>(at.x) / static_cast<float>(rc.right);
		const float ny = static_cast<float>(at.y) / static_cast<float>(rc.bottom);
		float area[4];
		for (int i = 0; i < 4; ++i)
			area[i] = input->_sherbet_ime_whisper_area[i].load(std::memory_order_relaxed);
		const bool in_area = nx >= area[0] && nx <= area[0] + area[2] && ny >= area[1] && ny <= area[1] + area[3];
		sherbet::ime::state st { input->_sherbet_ime_chat_open, input->_sherbet_ime_english_on_release,
			input->_sherbet_ime_shift_down, input->_sherbet_ime_alt_down, input->_sherbet_ime_alt_shift, input->_sherbet_ime_whisper };
		const sherbet::ime::action act = sherbet::ime::on_click(st, true, input->_sherbet_ime_korean_on_chat.load(std::memory_order_relaxed),
			in_area, input->is_blocking_mouse_input() || input->is_blocking_keyboard_input());
		input->_sherbet_ime_whisper = st.whisper;
		input->_sherbet_ime_whisper_active.store(st.whisper, std::memory_order_relaxed);
		if (act == sherbet::ime::action::to_korean)
			sherbet_ime_apply(1);
	};
	// 메뉴를 닫았거나 다른 프로그램에서 돌아왔을 때(렌더 스레드가 요청) — 키를 누르기 전에, 돌아오며 움직이는
	// 마우스 메시지에서 먼저 영문으로 바꾼다. 그래야 돌아와서 처음 누르는 무빙 키부터 영문이다.
	if (sherbet_ime_thread && (is_mouse_message || details.message == WM_INPUT || sherbet_kick) && !input->is_blocking_keyboard_input() &&
		input->_sherbet_ime_english_requested.load(std::memory_order_relaxed) &&
		input->_sherbet_ime_english_requested.exchange(false, std::memory_order_relaxed))
	{
		input->_sherbet_ime_chat_open = false;
		input->_sherbet_ime_english_on_release = false;
		input->_sherbet_ime_whisper = false;
		input->_sherbet_ime_whisper_active.store(false, std::memory_order_relaxed);
		input->_sherbet_ime_stale = sherbet::ime::stale();
		sherbet::ime::stuck_reset(input->_sherbet_ime_stuck);
		input->_sherbet_ime_tick_wanted.store(false, std::memory_order_relaxed);
		SHERBET_IME_LOG("english requested (menu closed / came back to the game)");
		sherbet_ime_apply(0);
	}
	// 사이드공지 작은 창이 열렸다(렌더 스레드가 요청) — 메뉴가 키보드를 잡고 있어도 한글로 바꾼다.
	// ⚠️ 키밀림 방지가 꺼져 있어도 바꾼다(윈도우가 영문이어도 한글로 치게 — 정렬 요청). 그래서 바꾸기 전 상태를
	//    기억해 두고, 창이 닫히면(restore 요청) 키밀림 방지가 꺼진 사람은 그 상태로 되돌린다 — 게임 중에 한글로
	//    남으면 무빙 키가 밀린다. 키밀림 방지가 켜진 사람은 메뉴를 닫을 때의 영문 요청이 처리한다.
	// 다음 메시지(마우스 움직임·raw input 이 쉴 새 없이 온다)에서 바로 처리되므로 첫 글자 전에 한글이 된다.
	if (GetWindowThreadProcessId(static_cast<HWND>(input->_window), nullptr) == GetCurrentThreadId())
	{
		if (input->_sherbet_ime_korean_requested.load(std::memory_order_relaxed) &&
			input->_sherbet_ime_korean_requested.exchange(false, std::memory_order_relaxed))
		{
			if (input->_sherbet_ime_saved_mode < 0)
				input->_sherbet_ime_saved_mode = sherbet_ime_switch(details.hwnd, -1); // 지금 상태(바꾸기 전)
			sherbet_ime_apply(1);
		}
		if (input->_sherbet_ime_restore_requested.load(std::memory_order_relaxed) &&
			input->_sherbet_ime_restore_requested.exchange(false, std::memory_order_relaxed))
		{
			if (input->_sherbet_ime_saved_mode >= 0 && !input->_sherbet_ime_enabled.load(std::memory_order_relaxed))
				sherbet_ime_apply(input->_sherbet_ime_saved_mode);
			input->_sherbet_ime_saved_mode = -1;
		}
	}
	// SHERBET: 프레임 신호 — 입력기 조합을 버리거나 입력기를 되돌리는 일은 전부 여기서(키 메시지 밖에서) 한다.
	if (sherbet_kick && sherbet_ime_thread)
	{
		const bool blocking = input->is_blocking_keyboard_input();
		// 채팅을 열기 전에 조합된 글자(sherbet_ime.hpp 의 stale) — 채팅 키 글자(T=ㅅ)는 그 키를 판단한 **뒤에** 조합에
		// 들어온다. 그래서 채팅 키를 누르고 있는 동안은 프레임마다, 뗀 뒤에 한 번 더 버린다.
		if (blocking)
			input->_sherbet_ime_stale = sherbet::ime::stale(); // 우리 메뉴가 키보드를 잡았다 — 채팅이 아니다
		else if (sherbet::ime::stale_on_tick(input->_sherbet_ime_stale))
			sherbet_ime_drop_composition(details.hwnd);
		// 게임 중인데 입력기가 한글이다(sherbet_ime.hpp 의 stuck) — 영문으로 되돌리고, 바뀐 뒤 상태를 읽어 표시를 갱신한다.
		if (sherbet::ime::stuck_on_tick(input->_sherbet_ime_stuck, !blocking && !input->_sherbet_ime_chat_open, static_cast<double>(GetTickCount64()) / 1000.0))
		{
			SHERBET_IME_LOG("stuck: force english try=%d raw=%08X", input->_sherbet_ime_stuck.tries, sherbet_ime_raw(details.hwnd));
			sherbet_ime_force_english(details.hwnd);
			sherbet_ime_apply(-1);
		}
		input->_sherbet_ime_tick_wanted.store(sherbet::ime::stale_running(input->_sherbet_ime_stale) || input->_sherbet_ime_stuck.pending, std::memory_order_relaxed);
	}
	if (sherbet_kick)
		return true; // 신호는 요청 처리용 — 게임에 보내지 않는다
	if (sherbet_lang)
	{
		// 자판은 이 메시지를 게임이 처리할 때 바뀐다 — 지금 바꾸면 덮인다. 영문 요청만 걸어 두면 다음 메시지
		// (마우스·raw input·렌더 스레드 신호)에서 바뀐 자판 위에 영문을 건다. 채팅 중이면 손대지 않는다.
		if (sherbet_ime_thread && !input->_sherbet_ime_chat_open && !input->is_blocking_keyboard_input())
			input->_sherbet_ime_english_requested.store(true, std::memory_order_relaxed);
		return false; // 게임에 그대로 보낸다
	}

	input->_mouse_position[0] = details.pt.x;
	input->_mouse_position[1] = details.pt.y;

	switch (details.message)
	{
	case WM_INPUT:
		RAWINPUT raw_data;
		if (UINT raw_data_size = sizeof(raw_data);
			GET_RAWINPUT_CODE_WPARAM(details.wParam) != RIM_INPUT || // Ignore all input sink messages (when window is not focused)
			GetRawInputData(reinterpret_cast<HRAWINPUT>(details.lParam), RID_INPUT, &raw_data, &raw_data_size, sizeof(raw_data.header)) == UINT(-1))
			break;
		switch (raw_data.header.dwType)
		{
		case RIM_TYPEMOUSE:
			is_mouse_message = true;

			// SHERBET: raw 상대 이동 누적(스프레이 트레이너). 게임이 마우스를 캡처하면 커서는
			// 화면 중앙에 고정되어 _mouse_position 이 움직이지 않으므로, 조준 이동을 알 수 있는
			// 경로는 lLastX/lLastY 뿐이다. 리쉐이드는 이 값을 읽고 그냥 버리고 있었다.
			//
			// ⚠️ 아래 레거시 조기 탈출(break)보다 **앞에** 둔다:
			//  - 그 break 의 목적은 "버튼·휠은 WM_LBUTTONDOWN/WM_MOUSEWHEEL 로도 오니 두 번
			//    세지 말자"다(특히 _mouse_wheel_delta 는 += 라 두 번 세면 값이 배가 된다).
			//    그런데 **레거시 메시지에는 상대 이동이 없다** — WM_MOUSEMOVE 가 주는 것은 클라이언트
			//    절대 좌표뿐이고 그건 이미 위에서 _mouse_position 으로 들어갔다. 즉 이 누적을
			//    두 번 세게 만들 다른 경로 자체가 존재하지 않는다(WM_INPUT 은 큐에서 한 번만 제거된다).
			//  - 반대로 뒤에 두면 RIDEV_NOLEGACY 를 쓰지 않고 raw input 만 추가로 등록한 게임에서는
			//    이동량을 통째로 못 얻는다. NOLEGACY 는 선택 사항이라 그런 게임이 흔하고,
			//    이 기능은 궤적이 대부분이다.
			//  - raw_data 는 바로 위에서 GetRawInputData 로 이미 받아 둔 것이라 API 호출도 늘지 않는다.
			//
			// MOUSE_MOVE_ABSOLUTE(태블릿·원격데스크톱 등)는 델타가 아니라 좌표라 건너뛴다.
			// 짝인 MOUSE_MOVE_RELATIVE 는 값이 0 이라 & 로 검사할 수 없어, ABSOLUTE 비트가
			// 꺼져 있는지로 판별한다.
			if ((raw_data.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0 &&
				(raw_data.data.mouse.lLastX != 0 || raw_data.data.mouse.lLastY != 0))
			{
				input->_raw_mouse_delta[0] += raw_data.data.mouse.lLastX;
				input->_raw_mouse_delta[1] += raw_data.data.mouse.lLastY;
				input->_raw_mouse_seen = true;
			}

			if (raw_input_window == s_raw_input_windows.end() || (raw_input_window->second & 0x2) == 0)
				break; // Input is already handled (since legacy mouse messages are enabled), so nothing to do here

			if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN)
				input->_keys[VK_LBUTTON] = 0x88, sherbet_ime_click(details.pt); // SHERBET: raw input 엔 좌표가 없다 — 그때의 커서 자리(위에서 창 좌표로 바꿔 둔 것)
			else if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_UP)
				input->_keys[VK_LBUTTON] = 0x08;
			if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_DOWN)
				input->_keys[VK_RBUTTON] = 0x88;
			else if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_UP)
				input->_keys[VK_RBUTTON] = 0x08;
			if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_DOWN)
				input->_keys[VK_MBUTTON] = 0x88;
			else if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_UP)
				input->_keys[VK_MBUTTON] = 0x08;

			if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_BUTTON_4_DOWN)
				input->_keys[VK_XBUTTON1] = 0x88;
			else if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_BUTTON_4_UP)
				input->_keys[VK_XBUTTON1] = 0x08;

			if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_BUTTON_5_DOWN)
				input->_keys[VK_XBUTTON2] = 0x88;
			else if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_BUTTON_5_UP)
				input->_keys[VK_XBUTTON2] = 0x08;

			if (raw_data.data.mouse.usButtonFlags & RI_MOUSE_WHEEL)
				input->_mouse_wheel_delta += static_cast<short>(raw_data.data.mouse.usButtonData) / WHEEL_DELTA;
			break;
		case RIM_TYPEKEYBOARD:
			if (raw_data.data.keyboard.VKey == 0)
				break; // Ignore messages without a valid key code

			if (raw_data.data.keyboard.VKey < 0xFF)
				sherbet_ime_key(raw_data.data.keyboard.VKey, (raw_data.data.keyboard.Flags & RI_KEY_BREAK) != 0); // SHERBET

			is_keyboard_message = true;
			// Do not block key up messages if the key down one was not blocked previously
			if (input->is_blocking_keyboard_input() && (raw_data.data.keyboard.Flags & RI_KEY_BREAK) != 0 && raw_data.data.keyboard.VKey < 0xFF && (input->_keys[raw_data.data.keyboard.VKey] & 0x04) == 0)
				is_keyboard_message = false;

			if (raw_input_window == s_raw_input_windows.end() || (raw_input_window->second & 0x1) == 0)
				break; // Input is already handled by 'WM_KEYDOWN' and friends (since legacy keyboard messages are enabled), so nothing to do here

			// Filter out prefix messages without a key code
			if (raw_data.data.keyboard.VKey < 0xFF)
				input->_keys[raw_data.data.keyboard.VKey] = (raw_data.data.keyboard.Flags & RI_KEY_BREAK) == 0 ? 0x88 : 0x08,
				input->_keys_time[raw_data.data.keyboard.VKey] = details.time;

			// No 'WM_CHAR' messages are sent if legacy keyboard messages are disabled, so need to generate text input manually here
			// Cannot use the ToUnicode function always as it seems to reset dead key state and thus calling it can break subsequent application input, should be fine here though since the application is already explicitly using raw input
			// Since Windows 10 version 1607 this supports the 0x2 flag, which prevents the keyboard state from being changed, so it is not a problem there anymore either way
			if (WCHAR ch[3] = {}; (raw_data.data.keyboard.Flags & RI_KEY_BREAK) == 0 && ToUnicode(raw_data.data.keyboard.VKey, raw_data.data.keyboard.MakeCode, input->_keys, ch, 2, 0x2))
				input->_text_input += ch;
			break;
		}
		break;
	case WM_CHAR:
		// SHERBET: 바로 전달된 확정 글자를 이미 넣었는데(sherbet_on_sent_ime_result), 게임이 그 메시지를
		// DefWindowProc 에 넘겨 같은 글자가 WM_CHAR 로 다시 오면 한 번만 넣는다. 파엠은 IME 메시지를 막아서
		// 다시 안 온다 — 다른 글자가 오면 기다리던 것을 버린다.
		if (!input->_sherbet_sent_result.empty())
		{
			if (input->_sherbet_sent_result.front() == static_cast<wchar_t>(details.wParam))
			{
				input->_sherbet_sent_result.erase(0, 1);
				break;
			}
			input->_sherbet_sent_result.clear();
		}
		input->_text_input += static_cast<wchar_t>(details.wParam);
		break;
	// SHERBET: 조합이 끝나 **확정된** 한글. 오버레이가 키보드를 잡고 있을 때만 우리가 소비한다
	// (안 잡고 있으면 게임 것이다 — 건드리면 게임 채팅 입력이 깨진다).
	// ⚠️ 소비하면 아래 반환값이 true 가 되어 메시지가 게임에 가지 않는다. 그래서 게임의
	//    DefWindowProc 이 WM_IME_CHAR 를 WM_CHAR 로 바꿔 되돌려보내는 일이 없고, 같은
	//    글자가 두 번 들어가지 않는다. (WM_IME_CHAR 는 여기서 따로 읽지 않는다 — 읽으면 중복이다.)
	// 한계: 조합 **중인** 글자는 화면에 안 보이고 완성된 순간 들어간다. 게임 위에 IME 조합창을
	//    띄울 방법이 없어서 감수한다.
	case WM_IME_COMPOSITION:
		// SHERBET: 조합 **중인** 글자(GCS_COMPSTR)도 읽어 둔다 — 오버레이가 입력칸 커서 자리에 그대로 그린다
		// (runtime_gui 의 sherbet_draw_ime_composition). 예전엔 완성된 글자만 받아서 '빈집' 을 치면
		// '집' 이 다음 글자를 칠 때까지 안 보였다. 결과(RESULTSTR)만 온 메시지·빈 메시지는 조합이 끝난 것이다.
		input->_text_composition.clear();
		if (input->is_blocking_keyboard_input())
		{
			if (const HIMC himc = ImmGetContext(details.hwnd); himc != nullptr)
			{
				if ((details.lParam & GCS_RESULTSTR) != 0)
				{
					if (const LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, nullptr, 0); bytes > 0)
					{
						std::wstring result(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
						ImmGetCompositionStringW(himc, GCS_RESULTSTR, result.data(), static_cast<DWORD>(bytes));
						input->_text_input += result;
					}
				}
				if ((details.lParam & GCS_COMPSTR) != 0)
				{
					if (const LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0); bytes > 0)
					{
						input->_text_composition.assign(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
						ImmGetCompositionStringW(himc, GCS_COMPSTR, input->_text_composition.data(), static_cast<DWORD>(bytes));
					}
				}
				ImmReleaseContext(details.hwnd, himc);
			}
		}
		break;
	case WM_IME_ENDCOMPOSITION:
		input->_text_composition.clear(); // SHERBET: 조합 끝(확정·취소) — 커서 자리 미리보기를 지운다
		break;
	case WM_KEYDOWN:
	case WM_SYSKEYDOWN:
	{
		const WPARAM ime_vk = sherbet_resolve_ime_vk(details.wParam, details.hwnd); // 한글 IME → 실제 키 복원
		const WPARAM vk = sherbet_overlay_vk(details.wParam, ime_vk); // 조합 중 먹힌 편집 키는 오버레이에 안 넘긴다
		assert(vk > 0 && vk < std::size(input->_keys));
		sherbet_ime_key(static_cast<UINT>(ime_vk), false); // SHERBET
		input->_keys[vk] = 0x88;
		input->_keys_time[vk] = details.time;
		if (input->is_blocking_keyboard_input())
			input->_keys[vk] |= 0x04;
		break;
	}
	case WM_KEYUP:
	case WM_SYSKEYUP:
	{
		const WPARAM ime_vk = sherbet_resolve_ime_vk(details.wParam, details.hwnd); // keydown 과 반드시 짝을 맞춘다
		const WPARAM vk = sherbet_overlay_vk(details.wParam, ime_vk);
		assert(vk > 0 && vk < std::size(input->_keys));
		sherbet_ime_key(static_cast<UINT>(ime_vk), true); // SHERBET
		// Do not block key up messages if the key down one was not blocked previously (so key does not get stuck for the application)
		if (input->is_blocking_keyboard_input() && (input->_keys[vk] & 0x04) == 0)
			is_keyboard_message = false;
		input->_keys[vk] = 0x08;
		input->_keys_time[vk] = details.time;
		break;
	}
	case WM_LBUTTONDOWN:
	case WM_LBUTTONDBLCLK: // Double clicking generates this sequence: WM_LBUTTONDOWN -> WM_LBUTTONUP -> WM_LBUTTONDBLCLK -> WM_LBUTTONUP, so handle it like a normal down
		input->_keys[VK_LBUTTON] = 0x88;
		{
			// SHERBET: 메시지가 말하는 클릭 자리(그 창 기준)를 게임 창 좌표로 옮겨서 본다.
			POINT at = { static_cast<short>(LOWORD(details.lParam)), static_cast<short>(HIWORD(details.lParam)) };
			if (details.hwnd != static_cast<HWND>(input->_window))
				MapWindowPoints(details.hwnd, static_cast<HWND>(input->_window), &at, 1);
			sherbet_ime_click(at);
		}
		break;
	case WM_LBUTTONUP:
		input->_keys[VK_LBUTTON] = 0x08;
		break;
	case WM_RBUTTONDOWN:
	case WM_RBUTTONDBLCLK:
		input->_keys[VK_RBUTTON] = 0x88;
		break;
	case WM_RBUTTONUP:
		input->_keys[VK_RBUTTON] = 0x08;
		break;
	case WM_MBUTTONDOWN:
	case WM_MBUTTONDBLCLK:
		input->_keys[VK_MBUTTON] = 0x88;
		break;
	case WM_MBUTTONUP:
		input->_keys[VK_MBUTTON] = 0x08;
		break;
	case WM_MOUSEWHEEL:
		input->_mouse_wheel_delta += GET_WHEEL_DELTA_WPARAM(details.wParam) / WHEEL_DELTA;
		break;
	case WM_XBUTTONDOWN:
		assert(HIWORD(details.wParam) == XBUTTON1 || HIWORD(details.wParam) == XBUTTON2);
		input->_keys[VK_XBUTTON1 + (HIWORD(details.wParam) - XBUTTON1)] = 0x88;
		break;
	case WM_XBUTTONUP:
		assert(HIWORD(details.wParam) == XBUTTON1 || HIWORD(details.wParam) == XBUTTON2);
		input->_keys[VK_XBUTTON1 + (HIWORD(details.wParam) - XBUTTON1)] = 0x08;
		break;
	}

	// SHERBET: 조합 중인 글자를 입력기에서 **직접 다시 읽는다**(오버레이가 키보드를 잡고 있을 때만).
	// WM_IME_COMPOSITION 알림만 믿으면 일부는 큐를 안 거치고 창 프로시저로 바로 가서 놓친다 — 백스페이스로
	// 조합을 다 지웠는데 커서 자리에 '렬' 이 남아 있던 증상(실측). 키를 누르고 뗄 때마다 읽으면 떼는 순간엔
	// 누른 키가 반영된 상태라 화면이 입력기와 어긋나지 않는다.
	if (input->is_blocking_keyboard_input())
	{
		if ((details.message >= WM_KEYFIRST && details.message <= WM_KEYLAST) || details.message == WM_IME_COMPOSITION || details.message == WM_IME_ENDCOMPOSITION)
		{
			std::wstring comp;
			if (const HIMC himc = ImmGetContext(details.hwnd); himc != nullptr)
			{
				if (const LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0); bytes > 0)
				{
					comp.assign(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
					ImmGetCompositionStringW(himc, GCS_COMPSTR, comp.data(), static_cast<DWORD>(bytes));
				}
				ImmReleaseContext(details.hwnd, himc);
			}
			input->_text_composition = std::move(comp);
		}
	}
	else if (!input->_text_composition.empty())
	{
		input->_text_composition.clear(); // 오버레이가 닫혔다 — 남은 미리보기를 지운다
	}

	return (is_mouse_message && input->is_blocking_mouse_input()) || (is_keyboard_message && input->is_blocking_keyboard_input());
}

void reshade::input::max_mouse_position(unsigned int position[2]) const
{
	RECT rect = {};
	GetClientRect(static_cast<HWND>(_window), &rect);
	position[0] = rect.right;
	position[1] = rect.bottom;
}

void reshade::input::next_frame()
{
	static const auto GetKeyState_trampoline = reshade::hooks::is_hooked(GetKeyState) ? reshade::hooks::call(HookGetKeyState, GetKeyState) : GetKeyState;
	static const auto GetAsyncKeyState_trampoline = reshade::hooks::is_hooked(GetAsyncKeyState) ? reshade::hooks::call(HookGetAsyncKeyState, GetAsyncKeyState) : GetAsyncKeyState;

	_frame_count++;

	// Backup key states from the last processed frame so that state transitions can be identified
	std::copy_n(_keys, 256, _last_keys);

	for (uint8_t &state : _keys)
		state &= ~0x08;

	// Reset any pressed down key states (apart from mouse buttons) that have not been updated for more than 5 seconds
	// Do not check mouse buttons here, since 'GetAsyncKeyState' always returns the state of the physical mouse buttons, not the logical ones in case they were remapped
	// See https://docs.microsoft.com/windows/win32/api/winuser/nf-winuser-getasynckeystate
	// And time is not tracked for mouse buttons anyway
	const DWORD time = GetTickCount();
	for (unsigned int i = 8; i < 256; ++i)
		if ((_keys[i] & 0x80) != 0 &&
			(time - _keys_time[i]) > 5000 &&
			(GetAsyncKeyState_trampoline(i) & 0x8000) == 0)
			(_keys[i] = 0x08);

	_text_input.clear();
	_mouse_wheel_delta = 0;
	_last_mouse_position[0] = _mouse_position[0];
	_last_mouse_position[1] = _mouse_position[1];

	// Update caps lock state
	_keys[VK_CAPITAL] |= GetKeyState_trampoline(VK_CAPITAL) & 0x1;

	// Update modifier key state
	if ((_keys[VK_MENU] & 0x88) != 0 &&
		(GetKeyState_trampoline(VK_MENU) & 0x8000) == 0)
		(_keys[VK_MENU] = 0x08);

	// Update print screen state (there is no key down message, but the key up one is received via the message queue)
	if ((_keys[VK_SNAPSHOT] & 0x80) == 0 &&
		(GetAsyncKeyState_trampoline(VK_SNAPSHOT) & 0x8000) != 0)
		(_keys[VK_SNAPSHOT] = 0x88),
		(_keys_time[VK_SNAPSHOT] = time);

	// Run through all forms of input blocking for all windows and establish whether any of them are blocking input
	const std::shared_lock<std::shared_mutex> lock(s_windows_mutex);

	s_block_mouse.store(std::any_of(s_windows.cbegin(), s_windows.cend(),
		[](const std::pair<HWND, std::weak_ptr<reshade::input>> &input_window) {
			return !input_window.second.expired() && input_window.second.lock()->is_blocking_mouse_input();
		}));
	s_block_keyboard.store(std::any_of(s_windows.cbegin(), s_windows.cend(),
		[](const std::pair<HWND, std::weak_ptr<reshade::input>> &input_window) {
			return !input_window.second.expired() && input_window.second.lock()->is_blocking_keyboard_input();
		}));
	s_block_cursor_warping.store(std::any_of(s_windows.cbegin(), s_windows.cend(),
		[](const std::pair<HWND, std::weak_ptr<reshade::input>> &input_window) {
			return !input_window.second.expired() && input_window.second.lock()->is_blocking_mouse_cursor_warping();
		}));
}

void reshade::input::block_mouse_cursor_warping(bool enable)
{
	static const auto ClipCursor_trampoline = reshade::hooks::is_hooked(ClipCursor) ? reshade::hooks::call(HookClipCursor, ClipCursor) : ClipCursor;

	// Some games setup ClipCursor with a tiny area which could make the cursor stay in that area instead of the whole window
	if (enable)
	{
		ClipCursor_trampoline(nullptr);
	}
	else if (_block_cursor_warping && (s_last_clip_cursor.right - s_last_clip_cursor.left) != 0 && (s_last_clip_cursor.bottom - s_last_clip_cursor.top) != 0)
	{
		// Restore previous clipping rectangle when not blocking mouse input
		ClipCursor_trampoline(&s_last_clip_cursor);
	}

	_block_cursor_warping = enable;
}

bool reshade::input::is_blocking_any_mouse_input(window_handle target)
{
	if (target != nullptr)
	{
		const std::shared_lock<std::shared_mutex> lock(s_windows_mutex);

		return std::any_of(s_windows.cbegin(), s_windows.cend(),
			[target](const std::pair<HWND, std::weak_ptr<input>> &input_window) {
				return !input_window.second.expired() && input_window.first == target && input_window.second.lock()->is_blocking_mouse_input();
			});
	}

	return s_block_mouse.load();
}
bool reshade::input::is_blocking_any_keyboard_input(window_handle target)
{
	if (target != nullptr)
	{
		const std::shared_lock<std::shared_mutex> lock(s_windows_mutex);

		return std::any_of(s_windows.cbegin(), s_windows.cend(),
			[target](const std::pair<HWND, std::weak_ptr<input>> &input_window) {
				return !input_window.second.expired() && input_window.first == target && input_window.second.lock()->is_blocking_keyboard_input();
			});
	}

	return s_block_keyboard.load();
}
bool reshade::input::is_blocking_any_mouse_cursor_warping()
{
	return s_block_cursor_warping.load();
}

extern "C" BOOL WINAPI HookGetMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax)
{
#ifndef RESHADE_TEST_APPLICATION
	DWORD mask = QS_ALLINPUT;
	if (wMsgFilterMin != 0 || wMsgFilterMax != 0)
	{
		mask = QS_POSTMESSAGE | QS_SENDMESSAGE;
		if (wMsgFilterMin <= WM_KEYLAST && wMsgFilterMax >= WM_KEYFIRST)
			mask |= QS_KEY;
		if ((wMsgFilterMin <= WM_MOUSELAST &&
			 wMsgFilterMax >= WM_MOUSEFIRST) ||
			(wMsgFilterMin <= WM_MOUSELAST + WM_NCMOUSEMOVE - WM_MOUSEMOVE &&
			 wMsgFilterMax >= WM_MOUSEFIRST + WM_NCMOUSEMOVE - WM_MOUSEMOVE))
			mask |= QS_MOUSE;
		if (wMsgFilterMin <= WM_TIMER && wMsgFilterMax >= WM_TIMER)
			mask |= QS_TIMER;
		if (wMsgFilterMin <= WM_PAINT && wMsgFilterMax >= WM_PAINT)
			mask |= QS_PAINT;
		if (wMsgFilterMin <= WM_HOTKEY && wMsgFilterMax >= WM_HOTKEY)
			mask |= QS_HOTKEY;
		if (wMsgFilterMin <= WM_INPUT && wMsgFilterMax >= WM_INPUT)
			mask |= QS_RAWINPUT;
	}

	// Implement 'GetMessage' with an additional trigger event (see also DLL_PROCESS_DETACH in dllmain.cpp for more explanation)
	while (!PeekMessageA(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, PM_REMOVE))
	{
		assert(g_exit_event != nullptr);

		if (MsgWaitForMultipleObjects(1, &g_exit_event, FALSE, INFINITE, mask) != (WAIT_OBJECT_0 + 1))
		{
			// Clear message structure, so application does not process it
			std::memset(lpMsg, 0, sizeof(MSG));
			// Do not return an error (-1), since this causes WPF to throw an exception
			return 1;
		}
	}
#else
	static const auto trampoline = reshade::hooks::call(HookGetMessageA);
	const BOOL result = trampoline(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax);
	if (result < 0) // If there is an error, the return value is negative (https://docs.microsoft.com/windows/win32/api/winuser/nf-winuser-getmessage)
		return result;

	assert(lpMsg != nullptr);

	if (lpMsg->hwnd != nullptr && reshade::input::handle_window_message(lpMsg))
	{
		// We still want 'WM_CHAR' messages, so translate message
		TranslateMessage(lpMsg);

		// Change message so it is ignored by the recipient window
		lpMsg->message = WM_NULL;
	}
#endif

	return lpMsg->message != WM_QUIT;
}
extern "C" BOOL WINAPI HookGetMessageW(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax)
{
#ifndef RESHADE_TEST_APPLICATION
	DWORD mask = QS_ALLINPUT;
	if (wMsgFilterMin != 0 || wMsgFilterMax != 0)
	{
		mask = QS_POSTMESSAGE | QS_SENDMESSAGE;
		if (wMsgFilterMin <= WM_KEYLAST && wMsgFilterMax >= WM_KEYFIRST)
			mask |= QS_KEY;
		if ((wMsgFilterMin <= WM_MOUSELAST &&
			 wMsgFilterMax >= WM_MOUSEFIRST) ||
			(wMsgFilterMin <= WM_MOUSELAST + WM_NCMOUSEMOVE - WM_MOUSEMOVE &&
			 wMsgFilterMax >= WM_MOUSEFIRST + WM_NCMOUSEMOVE - WM_MOUSEMOVE))
			mask |= QS_MOUSE;
		if (wMsgFilterMin <= WM_TIMER && wMsgFilterMax >= WM_TIMER)
			mask |= QS_TIMER;
		if (wMsgFilterMin <= WM_PAINT && wMsgFilterMax >= WM_PAINT)
			mask |= QS_PAINT;
		if (wMsgFilterMin <= WM_HOTKEY && wMsgFilterMax >= WM_HOTKEY)
			mask |= QS_HOTKEY;
		if (wMsgFilterMin <= WM_INPUT && wMsgFilterMax >= WM_INPUT)
			mask |= QS_RAWINPUT;
	}

	while (!PeekMessageW(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, PM_REMOVE))
	{
		assert(g_exit_event != nullptr);

		if (MsgWaitForMultipleObjects(1, &g_exit_event, FALSE, INFINITE, mask) != (WAIT_OBJECT_0 + 1))
		{
			std::memset(lpMsg, 0, sizeof(MSG));
			return 1;
		}
	}
#else
	static const auto trampoline = reshade::hooks::call(HookGetMessageW);
	const BOOL result = trampoline(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax);
	if (result < 0)
		return result;

	assert(lpMsg != nullptr);

	if (lpMsg->hwnd != nullptr && reshade::input::handle_window_message(lpMsg))
	{
		// We still want 'WM_CHAR' messages, so translate message
		TranslateMessage(lpMsg);

		// Change message so it is ignored by the recipient window
		lpMsg->message = WM_NULL;
	}
#endif

	return lpMsg->message != WM_QUIT;
}
extern "C" BOOL WINAPI HookPeekMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg)
{
	static const auto trampoline = reshade::hooks::call(HookPeekMessageA);
	if (!trampoline(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg) || lpMsg == nullptr)
		return FALSE;

	if (lpMsg->hwnd != nullptr && (wRemoveMsg & PM_REMOVE) != 0 && reshade::input::handle_window_message(lpMsg))
	{
		// We still want 'WM_CHAR' messages, so translate message
		TranslateMessage(lpMsg);

		// Change message so it is ignored by the recipient window
		lpMsg->message = WM_NULL;
	}

	return TRUE;
}
extern "C" BOOL WINAPI HookPeekMessageW(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg)
{
	static const auto trampoline = reshade::hooks::call(HookPeekMessageW);
	if (!trampoline(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg) || lpMsg == nullptr)
		return FALSE;

	if (lpMsg->hwnd != nullptr && (wRemoveMsg & PM_REMOVE) != 0 && reshade::input::handle_window_message(lpMsg))
	{
		// We still want 'WM_CHAR' messages, so translate message
		TranslateMessage(lpMsg);

		// Change message so it is ignored by the recipient window
		lpMsg->message = WM_NULL;
	}

	return TRUE;
}

extern "C" BOOL WINAPI HookPostMessageA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	// Do not allow mouse movement simulation while we block input
	if (reshade::input::is_blocking_any_mouse_input(hWnd) && Msg == WM_MOUSEMOVE)
		return TRUE;

	static const auto trampoline = reshade::hooks::call(HookPostMessageA);
	return trampoline(hWnd, Msg, wParam, lParam);
}
extern "C" BOOL WINAPI HookPostMessageW(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	if (reshade::input::is_blocking_any_mouse_input(hWnd) && Msg == WM_MOUSEMOVE)
		return TRUE;

	static const auto trampoline = reshade::hooks::call(HookPostMessageW);
	return trampoline(hWnd, Msg, wParam, lParam);
}

extern "C" BOOL WINAPI HookRegisterRawInputDevices(PCRAWINPUTDEVICE pRawInputDevices, UINT uiNumDevices, UINT cbSize)
{
#if RESHADE_VERBOSE_LOG
	reshade::log::message(
		reshade::log::level::debug,
		"Redirecting RegisterRawInputDevices(pRawInputDevices = %p, uiNumDevices = %u, cbSize = %u) ...",
		pRawInputDevices, uiNumDevices, cbSize);
#endif

	for (UINT i = 0; i < uiNumDevices; ++i)
	{
		const RAWINPUTDEVICE &device = pRawInputDevices[i];

#if RESHADE_VERBOSE_LOG
		reshade::log::message(reshade::log::level::debug, "> Dumping device registration at index %u:", i);
		reshade::log::message(reshade::log::level::debug, "  +-----------------------------------------+-----------------------------------------+");
		reshade::log::message(reshade::log::level::debug, "  | Parameter                               | Value                                   |");
		reshade::log::message(reshade::log::level::debug, "  +-----------------------------------------+-----------------------------------------+");
		reshade::log::message(reshade::log::level::debug, "  | UsagePage                               | %-39hu |", device.usUsagePage);
		reshade::log::message(reshade::log::level::debug, "  | Usage                                   | %-39hu |", device.usUsage);
		reshade::log::message(reshade::log::level::debug, "  | Flags                                   | %-39lu |", device.dwFlags);
		reshade::log::message(reshade::log::level::debug, "  | TargetWindow                            | %-39p |", device.hwndTarget);
		reshade::log::message(reshade::log::level::debug, "  +-----------------------------------------+-----------------------------------------+");
#endif

		if (device.usUsagePage != 1 || device.hwndTarget == nullptr)
			continue;

		reshade::input::register_window_with_raw_input(device.hwndTarget, device.usUsage == 0x06 && (device.dwFlags & RIDEV_NOLEGACY) != 0, device.usUsage == 0x02 && (device.dwFlags & RIDEV_NOLEGACY) != 0);
	}

	static const auto trampoline = reshade::hooks::call(HookRegisterRawInputDevices);
	if (!trampoline(pRawInputDevices, uiNumDevices, cbSize))
	{
		reshade::log::message(reshade::log::level::warning, "RegisterRawInputDevices failed with error code %lu.", GetLastError());
		return FALSE;
	}

	return TRUE;
}

extern "C" BOOL WINAPI HookClipCursor(const RECT *lpRect)
{
	s_last_clip_cursor = (lpRect != nullptr) ? *lpRect : RECT {};

	if (reshade::input::is_blocking_any_mouse_input() || reshade::input::is_blocking_any_mouse_cursor_warping())
		// Some applications clip the mouse cursor, so disable that while we want full control over mouse input
		lpRect = nullptr;

	static const auto trampoline = reshade::hooks::call(HookClipCursor);
	return trampoline(lpRect);
}

extern "C" BOOL WINAPI HookSetCursorPosition(int X, int Y)
{
	s_last_cursor_position.x = X;
	s_last_cursor_position.y = Y;

	if (reshade::input::is_blocking_any_mouse_cursor_warping())
		return TRUE;

	static const auto trampoline = reshade::hooks::call(HookSetCursorPosition);
	return trampoline(X, Y);
}
extern "C" BOOL WINAPI HookGetCursorPosition(LPPOINT lpPoint)
{
	if (reshade::input::is_blocking_any_mouse_input())
	{
		assert(lpPoint != nullptr);

		*lpPoint = s_last_cursor_position;

		return TRUE;
	}

	static const auto trampoline = reshade::hooks::call(HookGetCursorPosition);
	const BOOL result = trampoline(lpPoint);
	if (result)
	{
		assert(lpPoint != nullptr);

		// Update position in case it is not overriden via 'SetCursorPos'
		s_last_cursor_position = *lpPoint;
	}

	return result;
}

extern "C" auto WINAPI HookGetKeyState(int vKey) -> SHORT
{
	// Valid keyboard keys are between 8 and 255
	if ((vKey & 0xF8) != 0)
	{
		if (reshade::input::is_blocking_any_keyboard_input())
			return 0;
	}
	else if (vKey >= VK_LBUTTON && vKey <= VK_XBUTTON2)
	{
		// Some games use this API for mouse buttons
		if (reshade::input::is_blocking_any_mouse_input())
			return 0;
	}

	static const auto trampoline = reshade::hooks::call(HookGetKeyState);
	return trampoline(vKey);
}
extern "C" auto WINAPI HookGetAsyncKeyState(int vKey) -> SHORT
{
	// Valid keyboard keys are between 8 and 255
	if ((vKey & 0xF8) != 0)
	{
		if (reshade::input::is_blocking_any_keyboard_input())
			return 0;
	}
	else if (vKey >= VK_LBUTTON && vKey <= VK_XBUTTON2)
	{
		// Some games use this API for mouse buttons
		if (reshade::input::is_blocking_any_mouse_input())
			return 0;
	}

	static const auto trampoline = reshade::hooks::call(HookGetAsyncKeyState);
	return trampoline(vKey);
}
extern "C" BOOL WINAPI HookGetKeyboardState(PBYTE lpKeyState)
{
	static const auto trampoline = reshade::hooks::call(HookGetKeyboardState);
	const BOOL result = trampoline(lpKeyState);
	if (result)
	{
		if (reshade::input::is_blocking_any_mouse_input())
			std::memset(lpKeyState, 0, 7);
		if (reshade::input::is_blocking_any_keyboard_input())
			std::memset(lpKeyState + 7, 0, 256 - 7);
	}

	return result;
}

// This variant of raw input does not use 'WM_INPUT' messages, so a hook is necessary to block these inputs
extern "C" UINT WINAPI HookGetRawInputBuffer(PRAWINPUT pData, PUINT pcbSize, UINT cbSizeHeader)
{
	static const auto trampoline = reshade::hooks::call(HookGetRawInputBuffer);
	const UINT result = trampoline(pData, pcbSize, cbSizeHeader);
	// This is a high throughput API (i.e. 8 kHz mouse polling), so need a fast path to exit
	if (result == static_cast<UINT>(-1) || pData == nullptr || *pcbSize == 0 || !(reshade::input::is_blocking_any_mouse_input() || reshade::input::is_blocking_any_keyboard_input()))
		return result;

	using QWORD = UINT64;

	for (UINT i = 0; i < result; ++i, pData = NEXTRAWINPUTBLOCK(pData))
	{
		switch (pData->header.dwType)
		{
		case RIM_TYPEMOUSE:
			if (reshade::input::is_blocking_any_mouse_input())
			{
				pData->header.hDevice = nullptr;
				pData->header.wParam = RIM_INPUTSINK;

				// Zero mouse data, to ensure ignore input is ignored even if 'RIM_INPUTSINK' is not respected
				std::memset(&pData->data.mouse, 0, pData->header.dwSize - sizeof(RAWINPUTHEADER));
			}
			break;
		case RIM_TYPEKEYBOARD:
			if (reshade::input::is_blocking_any_keyboard_input())
			{
				// Supplying an invalid device will early-out SDL before it calls HID APIs to try and get an input report that we don't want it to see
				pData->header.hDevice = nullptr;
				// Most engines will honor the input sink state
				pData->header.wParam = RIM_INPUTSINK;

				if (0 == (pData->data.keyboard.Flags & RI_KEY_BREAK))
				{
					// Fake a key up message
					pData->data.keyboard.Flags |= RI_KEY_BREAK;
					pData->data.keyboard.VKey = 0;
				}
			}
			break;
		}
	}

	return result;
}

#include <concurrent_unordered_map.h>

static concurrency::concurrent_unordered_map<UINT64, std::pair<HHOOK, HOOKPROC>> s_windows_hooks;

template <DWORD hook_id, bool(*is_blocking_input)(reshade::input::window_handle)>
static LRESULT CALLBACK handle_windows_hook(int nCode, WPARAM wParam, LPARAM lParam)
{
	if ((nCode == HC_ACTION || nCode == HC_NOREMOVE) && !is_blocking_input(nullptr))
	{
		const UINT64 global_lookup_key = (static_cast<UINT64>(hook_id) << 32);
		const UINT64 thread_lookup_key = GetCurrentThreadId() | global_lookup_key;

		// Look up original hook function for the current thread and hook type
		if (const auto it = s_windows_hooks.find(thread_lookup_key);
			it != s_windows_hooks.end())
		{
			const HOOKPROC orig_hook_proc = it->second.second;
			// A non-zero result value prevents the system from passing the message to the target window procedure
			// In that case our 'GetMessage' and 'PeekMessage' hooks will not receive them, so ignore that result and continue with the hook chain instead below
			if (orig_hook_proc(nCode, wParam, lParam) == 0)
				return 0;
		}

		// Alternatively look up global hook function for this hook type (registered for thread ID zero)
		if (const auto it = s_windows_hooks.find(global_lookup_key);
			it != s_windows_hooks.end())
		{
			const HOOKPROC orig_hook_proc = it->second.second;
			if (orig_hook_proc(nCode, wParam, lParam) == 0)
				return 0;
		}
	}

	// Bypass the original hook function and continue with the hook chain
	return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

extern "C" HHOOK WINAPI HookSetWindowsHookExA(int idHook, HOOKPROC lpfn, HINSTANCE hmod, DWORD dwThreadId)
{
#if RESHADE_VERBOSE_LOG
	reshade::log::message(reshade::log::level::info, "Redirecting SetWindowsHookExA(idHook = %d, lpfn = %p, hmod = %p, dwThreadId = %lu) ...", idHook, lpfn, hmod, dwThreadId);
#endif

	HOOKPROC orig_hook_proc = lpfn;
	const UINT64 thread_lookup_key = dwThreadId | (static_cast<UINT64>(idHook) << 32);

	if (const auto it = s_windows_hooks.find(thread_lookup_key);
		it == s_windows_hooks.end() || it->second.first == nullptr)
	{
		switch (idHook)
		{
		case WH_MOUSE:
			lpfn = &handle_windows_hook<WH_MOUSE, reshade::input::is_blocking_any_mouse_input>;
			break;
		case WH_MOUSE_LL:
			lpfn = &handle_windows_hook<WH_MOUSE_LL, reshade::input::is_blocking_any_mouse_input>;
			break;
		case WH_KEYBOARD:
			lpfn = &handle_windows_hook<WH_KEYBOARD, reshade::input::is_blocking_any_keyboard_input>;
			break;
		case WH_KEYBOARD_LL:
			lpfn = &handle_windows_hook<WH_KEYBOARD_LL, reshade::input::is_blocking_any_keyboard_input>;
			break;
		}
	}
	else
	{
#if RESHADE_VERBOSE_LOG
		reshade::log::message(reshade::log::level::warning, "Windows hook function of type %d was already registered for thread %lu.", idHook, dwThreadId);
#endif
	}

	static const auto trampoline = reshade::hooks::call(HookSetWindowsHookExA);
	const HHOOK result = trampoline(idHook, lpfn, hmod, dwThreadId);

	if (result != nullptr && lpfn != orig_hook_proc)
	{
#if RESHADE_VERBOSE_LOG
		reshade::log::message(reshade::log::level::info, "Windows hook function of type %d registered for thread %lu.", idHook, dwThreadId);
#endif

		s_windows_hooks[thread_lookup_key] = std::make_pair(result, orig_hook_proc);
	}

	return result;
}
extern "C" HHOOK WINAPI HookSetWindowsHookExW(int idHook, HOOKPROC lpfn, HINSTANCE hmod, DWORD dwThreadId)
{
#if RESHADE_VERBOSE_LOG
	reshade::log::message(reshade::log::level::info, "Redirecting SetWindowsHookExW(idHook = %d, lpfn = %p, hmod = %p, dwThreadId = %lu) ...", idHook, lpfn, hmod, dwThreadId);
#endif

	HOOKPROC orig_hook_proc = lpfn;
	const UINT64 thread_lookup_key = dwThreadId | (static_cast<UINT64>(idHook) << 32);

	if (const auto it = s_windows_hooks.find(thread_lookup_key);
		it == s_windows_hooks.end() || it->second.first == nullptr)
	{
		switch (idHook)
		{
		case WH_MOUSE:
			lpfn = &handle_windows_hook<WH_MOUSE, reshade::input::is_blocking_any_mouse_input>;
			break;
		case WH_MOUSE_LL:
			lpfn = &handle_windows_hook<WH_MOUSE_LL, reshade::input::is_blocking_any_mouse_input>;
			break;
		case WH_KEYBOARD:
			lpfn = &handle_windows_hook<WH_KEYBOARD, reshade::input::is_blocking_any_keyboard_input>;
			break;
		case WH_KEYBOARD_LL:
			lpfn = &handle_windows_hook<WH_KEYBOARD_LL, reshade::input::is_blocking_any_keyboard_input>;
			break;
		}
	}
	else
	{
#if RESHADE_VERBOSE_LOG
		reshade::log::message(reshade::log::level::warning, "Windows hook function of type %d was already registered for thread %lu.", idHook, dwThreadId);
#endif
	}

	static const auto trampoline = reshade::hooks::call(HookSetWindowsHookExW);
	const HHOOK result = trampoline(idHook, lpfn, hmod, dwThreadId);

	if (result != nullptr && lpfn != orig_hook_proc)
	{
#if RESHADE_VERBOSE_LOG
		reshade::log::message(reshade::log::level::info, "Windows hook function of type %d registered for thread %lu.", idHook, dwThreadId);
#endif

		s_windows_hooks[thread_lookup_key] = std::make_pair(result, orig_hook_proc);
	}

	return result;
}
extern "C" BOOL  WINAPI HookUnhookWindowsHookEx(HHOOK hhk)
{
#if RESHADE_VERBOSE_LOG
	reshade::log::message(reshade::log::level::info, "Redirecting UnhookWindowsHookEx(hhk = %p) ...", hhk);
#endif

	for (const std::pair<UINT64, std::pair<HHOOK, HOOKPROC>> &hook : s_windows_hooks)
	{
		if (hook.second.first == hhk)
		{
#if RESHADE_VERBOSE_LOG
			reshade::log::message(reshade::log::level::info, "Windows hook function of type %d unregistered for thread %lu.", static_cast<int>(hook.first >> 32), static_cast<DWORD>(hook.first & 0xFFFFFFFF));
#endif

			s_windows_hooks[hook.first] = std::make_pair(nullptr, nullptr);
			break;
		}
	}

	static const auto trampoline = reshade::hooks::call(HookUnhookWindowsHookEx);
	return trampoline(hhk);
}
