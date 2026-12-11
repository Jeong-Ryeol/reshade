/*
 * Copyright (C) 2014 Patrick Mours
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <cstdint>
#include <atomic>
#include <string>
#include <memory>
#include <mutex>
#include "sherbet_ime.hpp" // SHERBET: 한글 키밀림 방지 상태(stale·stuck)

namespace reshade
{
	class input
	{
	public:
		enum key
		{
			key_button_left = 0x01, // VK_LBUTTON
			key_button_right = 0x02, // VK_RBUTTON
			key_button_middle = 0x04, // VK_MBUTTON
			key_button_xbutton1 = 0x05, // VK_XBUTTON1
			key_button_xbutton2 = 0x06, // VK_XBUTTON2

			key_ctrl = 0x11, // VK_CONTROL
			key_left_ctrl = 0xA2, // VK_LCONTROL
			key_right_ctrl = 0xA3, // VK_RCONTROL
			key_shift = 0x10, // VK_SHIFT
			key_left_shift = 0xA0, // VK_LSHIFT
			key_right_shift = 0xA1, // VK_RSHIFT
			key_alt = 0x12, // VK_MENU
			key_left_alt = 0xA4, // VK_LMENU
			key_right_alt = 0xA5, // VK_RMENU
			key_left_windows = 0x5B, // VK_LWIN
			key_right_windows = 0x5C, // VK_RWIN

			key_space = 0x20, // VK_SPACE
			key_backspace = 0x08, // VK_BACK
			key_tab = 0x09, // VK_TAB
			key_return = 0x0D, // VK_RETURN
			key_pause = 0x13, // VK_PAUSE
			key_caps_lock = 0x14, // VK_CAPITAL
			key_escape = 0x1B, // VK_ESCAPE
			key_left = 0x25, // VK_LEFT
			key_right = 0x27, // VK_RIGHT
			key_up = 0x26, // VK_UP
			key_down = 0x28, // VK_DOWN
			key_page_up = 0x21, // VK_PRIOR
			key_page_down = 0x22, // VK_NEXT
			key_end = 0x23, // VK_END
			key_home = 0x24, // VK_HOME
			key_print_screen = 0x2C, // VK_SNAPSHOT
			key_insert = 0x2D, // VK_INSERT
			key_delete = 0x2E, // VK_DELETE
			key_application = 0x5D, // VK_APPS
			key_num_lock = 0x90, // VK_NUMLOCK
			key_scroll_lock = 0x91, // VK_SCROLL

			key_comma = 0xBC, // VK_OEM_COMMA
			key_minus = 0xBD, // VK_OEM_MINUS
			key_period = 0xBE, // VK_OEM_PERIOD
			key_slash = 0xBF, // VK_OEM_2
			key_semicolon = 0xBA, // VK_OEM_1
			key_plus = 0xBB, // VK_OEM_PLUS
			key_left_bracket = 0xDB, // VK_OEM_4
			key_backslash = 0xDC, // VK_OEM_5
			key_right_bracket = 0xDD, // VK_OEM_6
			key_apostrophe = 0xDE, // VK_OEM_7
			key_grave_accent = 0xC0, // VK_OEM_3

			key_f1 = 0x70, // VK_F1
			key_f2 = 0x71, // VK_F2
			key_f3 = 0x72, // VK_F3
			key_f4 = 0x73, // VK_F4
			key_f5 = 0x74, // VK_F5
			key_f6 = 0x75, // VK_F6
			key_f7 = 0x76, // VK_F7
			key_f8 = 0x77, // VK_F8
			key_f9 = 0x78, // VK_F9
			key_f10 = 0x79, // VK_F10
			key_f11 = 0x80, // VK_F11
			key_f12 = 0x81, // VK_F12

			key_numpad_0 = 0x60, // VK_NUMPAD0
			key_numpad_1 = 0x61, // VK_NUMPAD1
			key_numpad_2 = 0x62, // VK_NUMPAD2
			key_numpad_3 = 0x63, // VK_NUMPAD3
			key_numpad_4 = 0x64, // VK_NUMPAD4
			key_numpad_5 = 0x65, // VK_NUMPAD5
			key_numpad_6 = 0x66, // VK_NUMPAD6
			key_numpad_7 = 0x67, // VK_NUMPAD7
			key_numpad_8 = 0x68, // VK_NUMPAD8
			key_numpad_9 = 0x69, // VK_NUMPAD9
			key_numpad_multiply = 0x6A, // VK_MULTIPLY
			key_numpad_add = 0x6B, // VK_ADD
			key_numpad_subtract = 0x6D, // VK_SUBTRACT
			key_numpad_decimal = 0x6E, // VK_DECIMAL
			key_numpad_divide = 0x6F, // VK_DIVIDE
		};
		enum button
		{
			button_left,
			button_right,
			button_middle,
			button_xbutton1,
			button_xbutton2,
		};

		/// <summary>
		/// A window handle (HWND).
		/// </summary>
		using window_handle = void *;

		explicit input(window_handle window);

		/// <summary>
		/// Registers a window using raw input with the input manager.
		/// </summary>
		/// <param name="window">Window handle of the target window.</param>
		/// <param name="no_legacy_keyboard"><c>true</c> if 'RIDEV_NOLEGACY' is set for the keyboard device, <c>false</c> otherwise.</param>
		/// <param name="no_legacy_mouse"><c>true</c> if 'RIDEV_NOLEGACY' is set for the mouse device, <c>false</c> otherwise.</param>
		static void register_window_with_raw_input(window_handle window, bool no_legacy_keyboard, bool no_legacy_mouse);
		/// <summary>
		/// Registers a window using normal input window messages with the input manager.
		/// </summary>
		/// <param name="window">Window handle of the target window.</param>
		/// <returns>Pointer to the input manager registered for this <paramref name="window"/>.</returns>
		static std::shared_ptr<input> register_window(window_handle window);

		// Before accessing input data with any of the member functions below, first call "lock()" and keep the returned object alive while accessing it.

		bool is_key_down(unsigned int keycode) const;
		bool is_key_pressed(unsigned int keycode) const;
		bool is_key_pressed(unsigned int keycode, bool ctrl, bool shift, bool alt, bool force_modifiers = false) const;
		bool is_key_pressed(const unsigned int key[4], bool force_modifiers = false) const { return is_key_pressed(key[0], key[1] != 0, key[2] != 0, key[3] != 0, force_modifiers); }
		bool is_key_released(unsigned int keycode) const;
		// SHERBET: 지난 프레임엔 안 눌려 있었는데 이번 프레임 사이에 눌렀다 떼서 지금은 떼어진 키(FPS 가 낮을 때 짧게 탁 친 키).
		bool sherbet_is_key_tapped(unsigned int keycode) const;
		bool is_key_repeated(unsigned int keycode) const;
		bool is_any_key_down() const;
		bool is_any_key_pressed() const;
		bool is_any_key_released() const;
		unsigned int last_key_pressed() const;
		unsigned int last_key_released() const;
		bool is_mouse_button_down(unsigned int button) const;
		bool is_mouse_button_pressed(unsigned int button) const;
		bool is_mouse_button_released(unsigned int button) const;
		bool is_any_mouse_button_down() const;
		bool is_any_mouse_button_pressed() const;
		bool is_any_mouse_button_released() const;
		auto mouse_wheel_delta() const { return _mouse_wheel_delta; }
		auto mouse_movement_delta_x() const { return static_cast<int>(_mouse_position[0] - _last_mouse_position[0]); }
		auto mouse_movement_delta_y() const { return static_cast<int>(_mouse_position[1] - _last_mouse_position[1]); }
		unsigned int mouse_position_x() const { return _mouse_position[0]; }
		unsigned int mouse_position_y() const { return _mouse_position[1]; }
		void max_mouse_position(unsigned int position[2]) const;

		// SHERBET: raw input 의 상대 이동(lLastX/lLastY) 누적.
		// 게임이 마우스를 캡처하면 커서는 화면 중앙에 고정되어 _mouse_position 이 움직이지 않으므로,
		// mouse_movement_delta_x/y() 로는 조준 이동을 알 수 없다. 스프레이 트레이너가 쓸 수 있는
		// 이동량은 이것뿐이다.
		// ⚠️ **읽으면 0 으로 리셋된다. 프레임당 정확히 한 번만 읽어야 한다.**
		//    두 번 읽으면 두 번째 호출자가 0 을 받고, 한 프레임 건너뛰면 다음 프레임에 합산돼 나온다.
		int raw_mouse_delta_x() { return take_raw_mouse_delta(0); }
		int raw_mouse_delta_y() { return take_raw_mouse_delta(1); }
		// 0 이 아닌 raw 상대 이동을 한 번이라도 받았으면 true(세션 내내 유지).
		// false 면 이 게임에서는 이동을 읽을 수 없다는 뜻이므로(raw input 미등록 · 절대좌표 장치),
		// UI 가 궤적을 조용히 비워 두지 말고 사용자에게 그대로 알려야 한다.
		bool raw_mouse_available() const { return _raw_mouse_seen; }

		/// <summary>
		/// Gets the character input as captured by 'WM_CHAR' for the current frame.
		/// </summary>
		const std::wstring &text_input() const { return _text_input; }
		/// <summary>
		/// SHERBET: 한글 입력기가 지금 조합 중인 글자(아직 확정 안 됨). 오버레이가 키보드를 잡고 있을 때만 채워진다.
		/// </summary>
		const std::wstring &text_composition() const { return _text_composition; }

		/// <summary>
		/// Set to <see langword="true"/> to prevent mouse input window messages from reaching the application.
		/// </summary>
		void block_mouse_input(bool enable);
		bool is_blocking_mouse_input() const { return _block_mouse; }
		static bool is_blocking_any_mouse_input(window_handle window = nullptr);
		/// <summary>
		/// Set to <see langword="true"/> to prevent keyboard input window messages from reaching the application.
		/// </summary>
		void block_keyboard_input(bool enable);
		bool is_blocking_keyboard_input() const { return _block_keyboard; }
		static bool is_blocking_any_keyboard_input(window_handle window = nullptr);
		/// <summary>
		/// Set to <see langword="true"/> to prevent 'SetCursorPos' calls from warping the cursor to a new position.
		/// </summary>
		void block_mouse_cursor_warping(bool enable);
		bool is_blocking_mouse_cursor_warping() const { return _block_cursor_warping; }
		static bool is_blocking_any_mouse_cursor_warping();

		/// <summary>
		/// Locks access to the input data so it cannot be modified in another thread.
		/// </summary>
		/// <returns>RAII object holding the lock, which releases it after going out of scope.</returns>
		auto lock() { return std::unique_lock<std::recursive_mutex>(_mutex); }

		/// <summary>
		/// Notifies the input manager to advance a frame.
		/// This updates input state to e.g. track whether a key was pressed this frame or before.
		/// </summary>
		void next_frame();

		/// <summary>
		/// Generates a human-friendly text representation of the specified <paramref name="keycode"/>.
		/// </summary>
		/// <param name="keycode">Virtual key code to use.</param>
		static std::string key_name(unsigned int keycode);
		/// <summary>
		/// Generates a human-friendly text representation of the specified <paramref name="key"/> shortcut.
		/// </summary>
		/// <param name="key">Key shortcut, consisting of [virtual key code, Ctrl, Shift, Alt].</param>
		static std::string key_name(const unsigned int key[4]);

		/// <summary>
		/// Internal window message procedure. This looks for input messages and updates state for the corresponding windows accordingly.
		/// </summary>
		/// <param name="message_data">Pointer to a <see cref="MSG"/> with the message data.</param>
		/// <returns><see langword="true"/> if the called should ignore this message, or <see langword="false"/> if it should pass it on to the application.</returns>
		static bool handle_window_message(const void *message_data);
		// SHERBET: 창 프로시저로 **바로 전달된**(SendMessage) WM_IME_COMPOSITION 의 확정 글자.
		// 스레드 훅(WH_CALLWNDPROC)이 부른다 — input_windows.cpp 의 sherbet_ime_callwnd 참고.
		static void sherbet_on_sent_ime_result(void *hwnd, intptr_t lparam);

		// SHERBET: 한글 키밀림 방지(sherbet_ime.hpp). 설정은 렌더 스레드가 매 프레임 넣고,
		// 입력기 전환은 창 스레드(메시지 훅)에서만 한다 — 입력기 컨텍스트가 창 스레드에 묶여 있다.
		// 채팅 키는 목록(최대 8개, sherbet::ime::kMaxChatKeys). 남는 칸은 0 으로 채운다.
		void sherbet_ime_config(bool enabled, const unsigned int *chat_vks, int count, bool korean_on_chat)
		{
			_sherbet_ime_enabled.store(enabled, std::memory_order_relaxed);
			for (int i = 0; i < kSherbetImeMaxChatKeys; ++i)
				_sherbet_ime_chat_vks[i].store(i < count ? chat_vks[i] : 0u, std::memory_order_relaxed);
			_sherbet_ime_korean_on_chat.store(korean_on_chat, std::memory_order_relaxed);
		}
		// SHERBET: 귓속말 — 채팅이 열린 채 이 영역(화면 비율 x, y, w, h)을 누르면 귓속말로 보고 Enter 에도 한글을 유지한다.
		// 영역을 아직 안 잡았으면(w 나 h 가 0) 꺼진 것과 같다.
		void sherbet_ime_whisper_config(bool enabled, const float area[4])
		{
			for (int i = 0; i < 4; ++i)
				_sherbet_ime_whisper_area[i].store(area[i], std::memory_order_relaxed);
			_sherbet_ime_whisper_on.store(enabled && area[2] > 0.0f && area[3] > 0.0f, std::memory_order_relaxed);
		}
		// 지금 귓속말 중으로 보고 있는가(렌더 스레드가 '이동 키를 길게 눌렀다' 를 볼 때 쓴다).
		bool sherbet_ime_whisper_active() const { return _sherbet_ime_whisper_active.load(std::memory_order_relaxed); }
		void sherbet_ime_request_english() { _sherbet_ime_english_requested.store(true, std::memory_order_relaxed); }
		// 사이드공지 작은 창이 열렸다 — 한글로(키밀림 방지가 꺼져 있어도). 메뉴가 키보드를 잡고 있어도 다음 메시지에서
		// 바꾸고, 바꾸기 전 상태를 기억해 둔다. 창이 닫히면 sherbet_ime_request_restore 로 되돌린다.
		void sherbet_ime_request_korean() { _sherbet_ime_korean_requested.store(true, std::memory_order_relaxed); }
		void sherbet_ime_request_restore() { _sherbet_ime_restore_requested.store(true, std::memory_order_relaxed); }
		// 위 요청들이 남아 있으면 게임 창에 신호 메시지를 보내 창 스레드가 **바로** 처리하게 한다(렌더 스레드에서 매 프레임).
		// 신호가 없으면 다음 마우스·키 메시지까지 기다려서, 사이드공지 창을 닫고 바로 T 를 누르면 입력기가 아직
		// 한글이라 T 가 'ㅅ' 으로 채팅칸에 들어갔다(실측). 신호는 handle_window_message 가 삼킨다(게임에 안 간다).
		void sherbet_ime_kick_if_pending();
		// 마지막으로 본 입력기 상태: -1 모름, 0 영문, 1 한글 (카드 상태 줄용)
		int sherbet_ime_mode() const { return _sherbet_ime_mode.load(std::memory_order_relaxed); }

		// SHERBET: 휴대폰 커서(sherbet_phone.hpp) — 채팅이 열려 있다고 보는 중인지를 키밀림 방지와 같은 규칙으로 따라간다
		// (그 옵션이 꺼져 있어도). 창 스레드가 키를 누를 때마다 고치고 렌더 스레드가 읽는다. 켜져 있을 때만 따라간다.
		void sherbet_phone_config(bool enabled)
		{
			_sherbet_phone_enabled.store(enabled, std::memory_order_relaxed);
			if (!enabled)
				_sherbet_phone_chat_open.store(false, std::memory_order_relaxed);
		}
		bool sherbet_phone_chat_open() const { return _sherbet_phone_chat_open.load(std::memory_order_relaxed); }
		// 이동 키를 길게 눌렀다 — 채팅이 마우스로 닫힌 것으로 본다(렌더 스레드).
		void sherbet_phone_chat_close() { _sherbet_phone_chat_open.store(false, std::memory_order_relaxed); }

	private:
		static bool is_keyboard_layout_german();

		// SHERBET: 누적값을 int 범위로 잘라 반환하고 0 으로 리셋한다.
		// 아무도 읽지 않는 프레임이 계속돼도(스프레이 트레이너가 꺼져 있거나 오버레이가 열려 있는 동안)
		// 부호 있는 정수 오버플로(UB)로 가지 않도록 누적 자체는 64비트로 한다.
		int take_raw_mouse_delta(int axis)
		{
			const int64_t value = _raw_mouse_delta[axis];
			_raw_mouse_delta[axis] = 0;
			if (value > INT32_MAX)
				return INT32_MAX;
			if (value < INT32_MIN)
				return INT32_MIN;
			return static_cast<int>(value);
		}

		std::recursive_mutex _mutex;
		window_handle _window;
		bool _block_mouse = false;
		bool _block_keyboard = false;
		bool _block_cursor_warping = false;
		uint8_t _keys[256] = {};
		uint8_t _last_keys[256] = {};
		unsigned int _keys_time[256] = {};
		short _mouse_wheel_delta = 0;
		unsigned int _mouse_position[2] = {};
		unsigned int _last_mouse_position[2] = {};
		int64_t _raw_mouse_delta[2] = {}; // SHERBET: raw input 상대 이동 누적(읽으면 리셋)
		bool _raw_mouse_seen = false;     // SHERBET: 상대 이동을 한 번이라도 받았는지
		std::atomic<bool> _sherbet_ime_enabled { false };
		static constexpr int kSherbetImeMaxChatKeys = 8; // = sherbet::ime::kMaxChatKeys (input.hpp 는 그 헤더를 안 끌어온다)
		std::atomic<unsigned int> _sherbet_ime_chat_vks[kSherbetImeMaxChatKeys] = {}; // 채팅 키 목록(렌더 스레드가 매 프레임 넣는다)
		std::atomic<bool> _sherbet_ime_korean_on_chat { true };
		std::atomic<bool> _sherbet_ime_english_requested { false };
		std::atomic<bool> _sherbet_ime_korean_requested { false }; // SHERBET: 사이드공지 작은 창 — 메뉴 안에서 한글로
		std::atomic<bool> _sherbet_ime_restore_requested { false }; // SHERBET: 작은 창이 닫혔다 — 열기 전 상태로
		int _sherbet_ime_saved_mode = -1; // 창 스레드 전용 — 한글로 바꾸기 전 상태(0/1), -1 = 바꾼 적 없음
		std::atomic<int> _sherbet_ime_mode { -1 };
		bool _sherbet_ime_chat_open = false;          // 창 스레드 전용(_mutex 아래)
		bool _sherbet_ime_english_on_release = false; // 창 스레드 전용 — Enter·Esc 를 떼면 영문으로
		bool _sherbet_ime_shift_down = false;         // 창 스레드 전용 — Shift+Alt(자판 전환) 판정용
		bool _sherbet_ime_alt_down = false;
		bool _sherbet_ime_alt_shift = false;
		bool _sherbet_ime_whisper = false;            // 창 스레드 전용 — 귓속말 창에서 치는 중
		std::atomic<bool> _sherbet_ime_whisper_on { false };
		std::atomic<float> _sherbet_ime_whisper_area[4] = {}; // 귓속말 버튼 자리(화면 비율 x, y, w, h)
		std::atomic<bool> _sherbet_ime_whisper_active { false }; // 창 스레드가 쓰고 렌더 스레드가 읽는다
		sherbet::ime::stale _sherbet_ime_stale;                  // 창 스레드 전용 — 채팅을 열기 전에 조합된 글자
		sherbet::ime::stuck _sherbet_ime_stuck;                  // 창 스레드 전용 — 게임 중인데 입력기가 한글이다
		std::atomic<bool> _sherbet_ime_tick_wanted { false };    // 창 스레드가 쓰고, 켜져 있는 동안 렌더 스레드가 매 프레임 신호를 보낸다
		std::atomic<bool> _sherbet_phone_enabled { false };   // SHERBET: 휴대폰 커서 — 켜져 있을 때만 채팅 상태를 따라간다
		std::atomic<bool> _sherbet_phone_chat_open { false }; // 창 스레드가 쓰고 렌더 스레드가 읽는다(이동 키로 닫을 땐 렌더 스레드도 쓴다)
		uint64_t _frame_count = 0; // Keep track of frame count to identify windows with a lot of rendering
		std::wstring _text_input;
		std::wstring _text_composition; // SHERBET: 조합 중인 글자 — 매 프레임 지우지 않는다(조합이 끝나야 지운다)
		std::wstring _sherbet_sent_result; // SHERBET: 바로 전달된 확정 글자 중 아직 WM_CHAR 로 다시 안 온 것(중복 거르기용)
	};

	class input_gamepad
	{
	public:
		enum button
		{
			button_a = 0x1000,
			button_b = 0x2000,
			button_x = 0x4000,
			button_y = 0x8000,
			button_dpad_up = 0x0001,
			button_dpad_down = 0x0002,
			button_dpad_left = 0x0004,
			button_dpad_right = 0x0008,
			button_back = 0x0020,
			button_start = 0x0010,
			button_left_thumb = 0x0040,
			button_right_thumb = 0x0080,
			button_left_shoulder = 0x0100,
			button_right_shoulder = 0x0200,
		};

		explicit input_gamepad();

		/// <summary>
		/// Loads XInput and creates or gets the gamepad input manager singleton.
		/// </summary>
		/// <returns>Pointer to the input manager.</returns>
		static std::shared_ptr<input_gamepad> load();

		/// <summary>
		/// Gets the connection status of the gamepad.
		/// </summary>
		bool is_connected() const { return _last_packet_num != 0; }

		bool is_button_down(unsigned int button) const;
		bool is_button_pressed(unsigned int button) const;
		bool is_button_released(unsigned int button) const;

		auto left_thumb_axis_x() const { return _left_thumb_axis_x; }
		auto left_thumb_axis_y() const { return _left_thumb_axis_y; }
		auto right_thumb_axis_x() const { return _right_thumb_axis_x; }
		auto right_thumb_axis_y() const { return _right_thumb_axis_y; }

		auto left_trigger_position() const { return _left_trigger; }
		auto right_trigger_position() const { return _right_trigger; }

		/// <summary>
		/// Notifies the gamepad input manager to advance a frame.
		/// </summary>
		void next_frame();

	private:
		uint16_t _buttons = 0;
		uint16_t _last_buttons = 0;
		float _left_trigger = 0.0f;
		float _right_trigger = 0.0f;
		float _left_thumb_axis_x = 0.0f;
		float _left_thumb_axis_y = 0.0f;
		float _right_thumb_axis_x = 0.0f;
		float _right_thumb_axis_y = 0.0f;
		uint32_t _last_packet_num = 0;
	};
}
