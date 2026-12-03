/*
 * Copyright (C) 2014 Patrick Mours
 * SPDX-License-Identifier: BSD-3-Clause
 */

#if RESHADE_GUI

#include "runtime.hpp"
#include "runtime_internal.hpp"
#include "version.h"
#include "dll_log.hpp"
#include "dll_resources.hpp"
#include "ini_file.hpp"
#include "addon_manager.hpp"
#include "input.hpp"
#include "imgui_widgets.hpp"
#include "localization.hpp"
#include "platform_utils.hpp"
#include "fonts/forkawesome.inl"
#include "sherbet_theme.hpp"
#include "sherbet_ui.hpp"
#include "sherbet_owner.h"
#include "sherbet_nodelock.hpp"
#include "sherbet_update.hpp"
#include "sherbet_license.hpp"
#include "sherbet_paid.hpp"
#include "sherbet_addon_compat.hpp"
#include "sherbet_bgview.hpp"
#include "sherbet_nudge.hpp"
#include "sherbet_fxinfo.hpp"
#include <stb_image.h> // 커스텀 조준점 PNG 로딩
#include <fstream>
#include <iterator> // std::istreambuf_iterator (조준점 파일 읽기)
#include <vector> // 조준점 폴더 파일 목록
#include <cmath> // std::abs, std::ceil, std::floor
#include <cctype> // std::tolower
#include <cstdlib> // std::strtol
#include <cstring> // std::memcmp, std::memcpy
#include <algorithm> // std::any_of, std::count_if, std::find, std::find_if, std::max, std::min, std::replace, std::rotate, std::search, std::swap, std::transform

extern bool resolve_path(std::filesystem::path &path, std::error_code &ec, const std::filesystem::path &base = g_reshade_base_path);

static bool string_contains(const std::string_view text, const std::string_view filter)
{
	return filter.empty() ||
		std::search(text.cbegin(), text.cend(), filter.cbegin(), filter.cend(),
			[](const char c1, const char c2) { // Search case-insensitive
				return (('a' <= c1 && c1 <= 'z') ? static_cast<char>(c1 - ' ') : c1) == (('a' <= c2 && c2 <= 'z') ? static_cast<char>(c2 - ' ') : c2);
			}) != text.cend();
}
static auto is_invalid_path_element(ImGuiInputTextCallbackData *data) -> int
{
	return data->EventChar == L'\"' || data->EventChar == L'*' || data->EventChar == L':' || data->EventChar == L'<' || data->EventChar == L'>' || data->EventChar == L'?' || data->EventChar == L'|';
}
static auto is_invalid_filename_element(ImGuiInputTextCallbackData *data) -> int
{
	// A file name cannot contain any of the following characters
	return is_invalid_path_element(data) || data->EventChar == L'/' || data->EventChar == L'\\';
}

template <typename F>
static void parse_errors(const std::string_view errors, F &&callback)
{
	for (size_t offset = 0, next; offset != std::string_view::npos; offset = next)
	{
		const size_t pos_error = errors.find(": ", offset);
		const size_t pos_error_line = errors.rfind('(', pos_error); // Paths can contain '(', but no ": ", so search backwards from the error location to find the line info
		if (pos_error == std::string_view::npos)
			break;

		const size_t pos_linefeed = errors.find('\n', pos_error);

		if (pos_error_line != std::string_view::npos && pos_error_line >= offset)
		{
			const std::string_view error_file = errors.substr(offset, pos_error_line - offset);
			const int error_line = static_cast<int>(std::strtol(errors.data() + pos_error_line + 1, nullptr, 10));
			const std::string_view error_text = errors.substr(pos_error + 2 /* skip space */, pos_linefeed - pos_error - 2);

			callback(error_file, error_line, error_text);
		}
		else
		{
			callback(std::string_view(), 0, errors.substr(offset, pos_linefeed - offset));
		}

		next = pos_linefeed != std::string_view::npos ? pos_linefeed + 1 : std::string_view::npos;
	}
}

template <typename T>
static std::string_view get_localized_annotation(T &object, const std::string_view ann_name, [[maybe_unused]] std::string language)
{
#if RESHADE_LOCALIZATION
	if (language.size() >= 2)
	{
		// Transform language name from e.g. 'en-US' to 'en_us'
		std::transform(language.begin(), language.end(), language.begin(),
			[](std::string::value_type c) {
				if (c == '-')
					return '_';
				return static_cast<std::string::value_type>(std::tolower(c));
			});

		for (int attempt = 0; attempt < 2; ++attempt)
		{
			const std::string_view localized_result = object.annotation_as_string(std::string(ann_name) + '_' + language);
			if (!localized_result.empty())
				return localized_result;
			else if (attempt == 0)
				language.erase(2); // Remove location information from language name, so that it e.g. becomes 'en'
		}
	}
#endif

	return object.annotation_as_string(ann_name);
}

static const ImVec4 COLOR_RED = ImColor(240, 100, 100);
static const ImVec4 COLOR_YELLOW = ImColor(204, 204, 0);

void reshade::runtime::init_gui()
{
	// Default shortcut: Home
	_overlay_key_data[0] = 0x24;
	_overlay_key_data[1] = false;
	_overlay_key_data[2] = false;
	_overlay_key_data[3] = false;

	ImGuiContext *const backup_context = ImGui::GetCurrentContext();
	_imgui_context = ImGui::CreateContext();

	ImGuiIO &imgui_io = _imgui_context->IO;
	imgui_io.IniFilename = nullptr;
	imgui_io.ConfigFlags = ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
	imgui_io.BackendFlags = ImGuiBackendFlags_HasMouseCursors | ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;

	ImGuiStyle &imgui_style = _imgui_context->Style;
	// Disable rounding by default
	imgui_style.GrabRounding = 0.0f;
	imgui_style.FrameRounding = 0.0f;
	imgui_style.ChildRounding = 0.0f;
	imgui_style.ScrollbarRounding = 0.0f;
	imgui_style.WindowRounding = 0.0f;
	imgui_style.WindowBorderSize = 0.0f;

	// Restore previous context in case this was called from a new runtime being created from an add-on event triggered by an existing runtime
	ImGui::SetCurrentContext(backup_context);
}
void reshade::runtime::deinit_gui()
{
	sherbet_bg_anim_release(); // SHERBET: GIF 배경 풀기 스레드를 세운다(메뉴가 다시 안 그려지면 영영 기다린다)
	ImGui::DestroyContext(_imgui_context);
}

void reshade::runtime::build_font_atlas()
{
	_imgui_context->Style.FontSizeBase = _font_size;

	if (!_rebuild_font_atlas)
		return;

	ImGuiContext *const backup_context = ImGui::GetCurrentContext();
	ImGui::SetCurrentContext(_imgui_context);

	// Remove any existing fonts from atlas first
	ImFontAtlas *const atlas = _imgui_context->IO.Fonts;
	atlas->Clear();

	std::error_code ec;
	_default_font_path.clear();

#if RESHADE_LOCALIZATION
	std::string language = _selected_language;
	if (language.empty())
		language = resources::get_current_language();

	if (language.compare(0, 2, "ar") == 0 ||
		language.compare(0, 2, "bg") == 0 ||
		language.compare(0, 2, "pl") == 0 ||
		language.compare(0, 2, "ru") == 0 ||
		language.compare(0, 2, "sl") == 0 ||
		language.compare(0, 2, "tr") == 0 ||
		language.compare(0, 2, "th") == 0)
	{
		// Microsoft Sans Serif
		_default_font_path = L"C:\\Windows\\Fonts\\micross.ttf";
	}
	else
	if (language.compare(0, 2, "ja") == 0)
	{
		// Morisawa BIZ UDGothic Regular, available since Windows 10 October 2018 Update (1809) Build 17763.1
		_default_font_path = L"C:\\Windows\\Fonts\\BIZ-UDGothicR.ttc";
		// Fall back to MS Gothic if it does not exist
		if (!std::filesystem::exists(_default_font_path, ec))
			_default_font_path = L"C:\\Windows\\Fonts\\msgothic.ttc";
	}
	else
	if (language.compare(0, 2, "ko") == 0)
	{
		// Malgun Gothic
		_default_font_path = L"C:\\Windows\\Fonts\\malgun.ttf";
	}
	else
	if (language.compare(0, 2, "zh") == 0)
	{
		// Simplified Chinese (zh-CN, zh-SG, ...)
		if (language.find("HK") == std::string::npos && language.find("TW") == std::string::npos && language.find("Hant") == std::string::npos)
		{
			// Microsoft YaHei
			_default_font_path = L"C:\\Windows\\Fonts\\msyh.ttc";
			// Fall back to SimSun if it does not exist
			if (!std::filesystem::exists(_default_font_path, ec))
				_default_font_path = L"C:\\Windows\\Fonts\\simsun.ttc";
		}
		// Traditional Chinese (zh-HK, zh-TW, zh-Hant, ...)
		else
		{
			// Microsoft JhengHei
			_default_font_path = L"C:\\Windows\\Fonts\\msjh.ttc";
			// Fall back to MingLiU if it does not exist
			if (!std::filesystem::exists(_default_font_path, ec))
				_default_font_path = L"C:\\Windows\\Fonts\\mingliu.ttc";
		}
	}
#endif

	const auto add_font_from_file = [atlas](std::filesystem::path &font_path, const ImFontConfig *font_config, std::error_code &ec) -> bool {
		if (font_path.empty())
		{
			atlas->AddFontDefault(font_config);
			return true;
		}

		if (resolve_path(font_path, ec))
		{
			if (FILE *const file = _wfsopen(font_path.c_str(), L"rb", SH_DENYNO))
			{
				fseek(file, 0, SEEK_END);
				const size_t file_size = ftell(file);
				fseek(file, 0, SEEK_SET);

				void *data = IM_ALLOC(file_size);
				const size_t file_size_read = fread(data, 1, file_size, file);
				fclose(file);

				if (file_size_read != file_size)
					IM_FREE(data);
				else if (atlas->AddFontFromMemoryTTF(data, static_cast<int>(file_size), 0.0f, font_config))
					return true;
			}
		}

		// Use default font if custom font failed to load
		atlas->AddFontDefault(font_config);
		return false;
	};

	ImFontConfig cfg;
	std::filesystem::path resolved_font_path;

	// SHERBET: 기본 빌드는 Latin/숫자 베이스로 임베드 Fredoka(동글동글 귀여운) 사용.
	// 병합 순서상 먼저 온 폰트가 해당 글자를 담당하므로, Fredoka 를 먼저 깔면
	// 숫자/영어=Fredoka, 뒤에 병합되는 Jua 는 한글만 채운다.
	const bool sherbet_font = _font_path.empty();
	if (sherbet_font)
	{
		ImFontConfig latin_cfg = cfg;
		const resources::data_resource fredoka = resources::load_data_resource(IDR_FONT_SHERBET_LATIN);
		void *fredoka_data = IM_ALLOC(fredoka.data_size);
		memcpy(fredoka_data, fredoka.data, fredoka.data_size);
		atlas->AddFontFromMemoryTTF(fredoka_data, static_cast<int>(fredoka.data_size), 0.0f, &latin_cfg);

		cfg.MergeMode = true;
		cfg.PixelSnapH = true;
	}

#if RESHADE_LOCALIZATION
	// Add latin font (Sherbet 기본 폰트를 쓸 땐 Fredoka 가 이미 Latin 베이스라 생략)
	if (!sherbet_font)
	{
		resolved_font_path = _latin_font_path;
		if (!_default_font_path.empty())
		{
			if (!add_font_from_file(resolved_font_path, &cfg, ec))
				log::message(log::level::error, "Failed to load latin font from '%s' with error code %d!", resolved_font_path.u8string().c_str(), ec.value());

			cfg.MergeMode = true;
			cfg.PixelSnapH = true;
		}
	}
#endif

	// Add main font — SHERBET: 사용자 지정 폰트가 없으면 임베드 Jua 사용(한글 포함)
	if (_font_path.empty())
	{
		ImFontConfig jua_cfg = cfg;
		const resources::data_resource jua = resources::load_data_resource(IDR_FONT_SHERBET_BODY);
		// 아틀라스는 데이터를 소유하지 않으므로 복사본을 넘긴다
		void *jua_data = IM_ALLOC(jua.data_size);
		memcpy(jua_data, jua.data, jua.data_size);
		atlas->AddFontFromMemoryTTF(jua_data, static_cast<int>(jua.data_size), 0.0f, &jua_cfg);

		cfg.MergeMode = true;
		cfg.PixelSnapH = true;
		atlas->AddFontFromMemoryCompressedBase85TTF(FONT_ICON_BUFFER_NAME_FK, 0.0f, &cfg);
	}
	else
	{
		resolved_font_path = _font_path;
		if (!add_font_from_file(resolved_font_path, &cfg, ec))
			log::message(log::level::error, "Failed to load font from '%s' with error code %d!", resolved_font_path.u8string().c_str(), ec.value());

		cfg.MergeMode = true;
		cfg.PixelSnapH = true;
		atlas->AddFontFromMemoryCompressedBase85TTF(FONT_ICON_BUFFER_NAME_FK, 0.0f, &cfg);

		// SHERBET: 구매자가 고른 글꼴(ini [STYLE] Font=/LatinFont=)에 한글이 없으면 한글이 전부 '?' 로 찍혔다
		// (티켓 A18 — 글꼴 파일이 없어 ProggyClean 으로 떨어진 경우도 같다). 내장 한글 글꼴(Jua)을 **맨 뒤에** 병합한다.
		// 병합 체인은 앞에 온 글꼴이 그 글자를 담당하므로, 고른 글꼴에 있는 글자는 고른 글꼴 그대로 보이고
		// 없는 글자(한글)만 Jua 가 채운다. 데이터는 아틀라스가 해제하므로 위 Jua 와 마찬가지로 복사본을 넘긴다.
#ifdef SHERBET_UI_HARNESS
		if (GetEnvironmentVariableW(L"SHERBET_UIH_NOFONTFIX", nullptr, 0) == 0) // 화면 점검 빌드 전용: 고치기 전 모습 비교
#endif
		{
			const resources::data_resource jua_fill = resources::load_data_resource(IDR_FONT_SHERBET_BODY);
			void *jua_fill_data = IM_ALLOC(jua_fill.data_size);
			memcpy(jua_fill_data, jua_fill.data, jua_fill.data_size);
			atlas->AddFontFromMemoryTTF(jua_fill_data, static_cast<int>(jua_fill.data_size), 0.0f, &cfg);
		}
	}

	// Add editor font
	resolved_font_path = _editor_font_path.empty() ? _default_editor_font_path : _editor_font_path;
	if (resolved_font_path != _font_path)
	{
		if (!add_font_from_file(resolved_font_path, nullptr, ec))
			log::message(log::level::error, "Failed to load editor font from '%s' with error code %d!", resolved_font_path.u8string().c_str(), ec.value());
	}

	// SHERBET 제목 폰트(Gaegu) — merge 아님, 별도 폰트
	{
		ImFontConfig title_cfg;
		title_cfg.MergeMode = false;
		const resources::data_resource gaegu = resources::load_data_resource(IDR_FONT_SHERBET_TITLE);
		void *gaegu_data = IM_ALLOC(gaegu.data_size);
		memcpy(gaegu_data, gaegu.data, gaegu.data_size);
		_sherbet_title_font = atlas->AddFontFromMemoryTTF(gaegu_data, static_cast<int>(gaegu.data_size), _font_size * 1.4f, &title_cfg);

		// ⚠️ 아이콘 글리프를 **제목 폰트에도** 병합한다(본문 폰트에만 병합하면 부족하다).
		// 안 하면 제목 폰트를 Push 한 상태에서 그린 ICON_FK_* 가 전부 '?' 로 나온다.
		// 해당되는 곳: 「에임」·「최적화」·「Market」 탭 제목, 로그인 패널, 노드락 안내, 롤백 화면 —
		// 하필 제품에서 가장 눈에 띄는 여섯 군데다(2026-07-31 실물 스크린샷으로 확인).
		// MergeMode 는 **직전에 추가한 폰트**에 붙으므로 반드시 Gaegu 바로 뒤에 와야 한다.
		ImFontConfig title_icon_cfg;
		title_icon_cfg.MergeMode = true;
		title_icon_cfg.PixelSnapH = true;
		atlas->AddFontFromMemoryCompressedBase85TTF(FONT_ICON_BUFFER_NAME_FK, 0.0f, &title_icon_cfg);

		// ⚠️ 아이콘 병합만으로는 부족하다. Gaegu cmap 에는 라틴 문장부호가 통째로 없다 —
		//    직접 파싱으로 확인: U+00B7(·) gid=0, U+2014(—) gid=0. ForkAwesome 은 0xF001~0xF32F
		//    범위뿐이라 그 구멍을 못 메운다. ImGui 1.92 는 폰트 간 폴백을 하지 않고
		//    FallbackChar 후보 {U+FFFD, '?', ' '} 중 첫 히트를 쓰는데 Gaegu 엔 U+FFFD 도 없어
		//    **'?' 로 확정 렌더**된다. 그래서 스플래시 제목이 "Sherbet <테마> ? by 정렬" 로 나왔다
		//    (오버레이를 한 번도 안 여는 구매자가 보는 유일한 화면이다).
		//    Fredoka 에는 U+00B7 gid=222, U+2014 gid=230 이 있어 구멍만 메워 준다 —
		//    먼저 추가된 Gaegu 가 우선이므로 한글·라틴의 **모양은 바뀌지 않는다**.
		// ⚠️ 위 Fredoka 포인터(fredoka_data)를 재사용하면 아틀라스가 두 번 free 해 크래시한다.
		//    반드시 새로 IM_ALLOC 한 복사본을 넘긴다.
		ImFontConfig title_fill_cfg;
		title_fill_cfg.MergeMode = true;
		title_fill_cfg.PixelSnapH = true;
		const resources::data_resource title_fill = resources::load_data_resource(IDR_FONT_SHERBET_LATIN);
		void *title_fill_data = IM_ALLOC(title_fill.data_size);
		memcpy(title_fill_data, title_fill.data, title_fill.data_size);
		atlas->AddFontFromMemoryTTF(title_fill_data, static_cast<int>(title_fill.data_size), 0.0f, &title_fill_cfg);
	}

	ImGui::SetCurrentContext(backup_context);

	_rebuild_font_atlas = false;
}

void reshade::runtime::load_config_gui(const ini_file &config)
{
	if (_input_gamepad != nullptr)
		_imgui_context->IO.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
	else
		_imgui_context->IO.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;

	const auto config_get = [&config](const std::string &section, const std::string &key, auto &values) {
		if (config.get(section, key, values))
			return true;
		// Fall back to global configuration when an entry does not exist in the local configuration
		return global_config().get(section, key, values);
	};

	config_get("INPUT", "KeyOverlay", _overlay_key_data);
	config_get("INPUT", "KeyFPS", _fps_key_data);
	config_get("INPUT", "KeyFrameTime", _frametime_key_data);
	config_get("INPUT", "InputProcessing", _input_processing_mode);

#if RESHADE_LOCALIZATION
	config_get("OVERLAY", "Language", _selected_language);
#endif

	config.get("OVERLAY", "ClockFormat", _clock_format);
	config.get("OVERLAY", "SherbetOsdX", _sherbet_osd_x);
	config.get("OVERLAY", "SherbetOsdY", _sherbet_osd_y);
	config.get("OVERLAY", "SherbetOsdHorizontal", _sherbet_osd_horizontal);
	// SHERBET: 스프레이 트레이너. 두 토글은 독립이고 기본은 둘 다 꺼짐.
	config.get("OVERLAY", "SherbetSprayLive", _sherbet_spray_live);
	config.get("OVERLAY", "SherbetSprayChart", _sherbet_spray_chart);
	config.get("OVERLAY", "SherbetSprayOverlay5", _sherbet_spray_overlay5);
	config.get("OVERLAY", "SherbetAlarmOn", _sherbet_alarm_on);
	config.get("OVERLAY", "SherbetAlarmHour", _sherbet_alarm_hour);
	config.get("OVERLAY", "SherbetAlarmMin", _sherbet_alarm_min);
	config.get("OVERLAY", "SherbetAlarmSecs", _sherbet_alarm_secs);
	config.get("OVERLAY", "SherbetAlarmText", _sherbet_alarm_text);
	config.get("OVERLAY", "SherbetImeOn", _sherbet_ime_on);
	config.get("OVERLAY", "SherbetImeKoreanOnChat", _sherbet_ime_korean_on_chat);
	config.get("OVERLAY", "SherbetImeShow", _sherbet_ime_show);
	config.get("OVERLAY", "SherbetImePos", _sherbet_ime_pos);
	_sherbet_ime_pos[0] = ImClamp(_sherbet_ime_pos[0], 0.0f, 1.0f);
	_sherbet_ime_pos[1] = ImClamp(_sherbet_ime_pos[1], 0.0f, 1.0f);
	config.get("OVERLAY", "SherbetImeWhisperOn", _sherbet_ime_whisper_on);
	config.get("OVERLAY", "SherbetImeWhisperArea", _sherbet_ime_whisper_area);
	for (float &v : _sherbet_ime_whisper_area)
		v = ImClamp(v, 0.0f, 1.0f);
	{
		// 채팅 키 목록. 없으면(1.13.2 까지의 설정) 예전 채팅 키 1·2 를 이어받고 F9(이모트)·F10(치장)을 더한다.
		// 사용자가 키를 전부 지워 저장했다면 0 만 든 목록이 있으므로 기본값으로 되살리지 않는다.
		unsigned int keys[sherbet::ime::kMaxChatKeys] = {};
		if (config.get("INPUT", "SherbetImeChatKeys", keys))
		{
			_sherbet_ime_chat_keys = sherbet::ime::sanitize_chat_keys(std::begin(keys), std::end(keys));
		}
		else
		{
			unsigned int k1[4] = { 'T', 0, 0, 0 }, k2[4] = { 0x76, 0, 0, 0 };
			config_get("INPUT", "SherbetImeChatKey", k1);
			config_get("INPUT", "SherbetImeChatKey2", k2);
			const unsigned int merged[] = { k1[0], k2[0], 0x78, 0x79 };
			_sherbet_ime_chat_keys = sherbet::ime::sanitize_chat_keys(std::begin(merged), std::end(merged));
		}
		_sherbet_ime_key_rows = 0; // 설정 카드에 보일 칸 = 들어 있는 키 수(sanitize 가 앞으로 모아 둔다)
		while (_sherbet_ime_key_rows < sherbet::ime::kMaxChatKeys && _sherbet_ime_chat_keys.k[_sherbet_ime_key_rows] != 0)
			++_sherbet_ime_key_rows;
	}
	config_get("INPUT", "SherbetSideChatKey", _sherbet_side_chat_key);
	{
		// 사이드공지 단축키(멀티키). 값이 없으면 기본값(스페이스바 + `)을 그대로 둔다 — 빈 조합으로 덮지 않는다.
		unsigned int sk[sherbet::hotkey::kMaxKeys] = {};
		if (config.get("INPUT", "SherbetSideHotkey", sk))
			_sherbet_side_key = sherbet::hotkey::sanitize(sk);
	}
	config.get("OVERLAY", "SherbetSideDelay", _sherbet_side_delay_ms);
	_sherbet_side_delay_ms = std::clamp(_sherbet_side_delay_ms, sherbet::sidenotice::kMinChatDelayMs, sherbet::sidenotice::kMaxChatDelayMs);
	config.get("OVERLAY", "SherbetSidePos", _sherbet_side_pos);
	_sherbet_side_pos[0] = ImClamp(_sherbet_side_pos[0], 0.0f, 1.0f);
	_sherbet_side_pos[1] = ImClamp(_sherbet_side_pos[1], 0.0f, 0.95f);
	config.get("OVERLAY", "SherbetAdOn", _sherbet_ad_on);
	config.get("OVERLAY", "SherbetAdInterval", _sherbet_ad_interval);
	config.get("OVERLAY", "SherbetAdSecs", _sherbet_ad_secs);
	config.get("OVERLAY", "SherbetAdText", _sherbet_ad_text);
	config.get("OVERLAY", "SherbetAfkOn", _sherbet_afk_on);
	config.get("OVERLAY", "SherbetAfkMinutes", _sherbet_afk_minutes);
	config.get("OVERLAY", "SherbetPhoneCursorOn", _sherbet_phone_on);
	config.get("OVERLAY", "SherbetAdShow", _sherbet_ad_show);
	config.get("OVERLAY", "SherbetAfkShow", _sherbet_afk_show);
	config.get("OVERLAY", "SherbetTimerPos", _sherbet_timer_pos);
	_sherbet_timer_pos[0] = ImClamp(_sherbet_timer_pos[0], 0.0f, 1.0f);
	_sherbet_timer_pos[1] = ImClamp(_sherbet_timer_pos[1], 0.0f, 1.0f);
	config.get("OVERLAY", "SherbetSettingsSeg", _sherbet_settings_seg);
	if (_sherbet_settings_seg < 0 || _sherbet_settings_seg > 3)
		_sherbet_settings_seg = 0;
	config.get("OVERLAY", "SherbetMagOn", _sherbet_mag_on);
	config.get("OVERLAY", "SherbetMagZoom", _sherbet_mag_zoom);
	config.get("OVERLAY", "SherbetMagOpacity", _sherbet_mag_opacity);
	{
		float mr[4] = { _sherbet_mag_rect.x, _sherbet_mag_rect.y, _sherbet_mag_rect.w, _sherbet_mag_rect.h };
		config.get("OVERLAY", "SherbetMagRect", mr);
		// 손으로 고친 ini 여도 화면 밖/0크기가 되지 않게 자른다.
		_sherbet_mag_rect = sherbet::mag::sanitize(sherbet::mag::rect{ mr[0], mr[1], mr[2], mr[3] });
	}
	config.get("OVERLAY", "SherbetMagAnchor", _sherbet_mag_anchor);
	config.get("OVERLAY", "SherbetMagCapRes", _sherbet_mag_cap_res);
	// SHERBET: 돋보기 위치 프리셋 + 멀티키 단축키. 손으로 고친 ini 여도 화면 밖·배율 0·
	// 못 쓰는 키가 들어오지 않게 하나하나 정리해서 받는다.
	{
		unsigned int xk[sherbet::hotkey::kMaxKeys] = {};
		config.get("INPUT", "SherbetKeyCrosshair", xk);
		_sherbet_xh_key = sherbet::hotkey::sanitize(xk);
		// 이상한 값(손으로 고친 ini)은 toggle_mode 가 발로란트로 돌린다. 켜져 있는 상태에서 끌 땐
		// 그 순간의 모드를 기억하므로, 여기 값은 '꺼진 채 시작했을 때' 만 쓰인다.
		config.get("SHERBET", "CrosshairLastMode", _sherbet_xh_last_mode);

		int count = 0;
		config.get("OVERLAY", "SherbetMagPresetCount", count);
		count = std::clamp(count, 0, sherbet::mag::kMaxPresets);
		_sherbet_mag_presets.clear();
		for (int i = 0; i < count; ++i)
		{
			const std::string k = "SherbetMagPreset" + std::to_string(i);
			sherbet::mag::preset p;
			config.get("OVERLAY", k + "Name", p.name);
			p.name = sherbet::mag::clean_name(p.name, sherbet::mag::default_preset_name(i + 1));
			float r[4] = { p.r.x, p.r.y, p.r.w, p.r.h };
			config.get("OVERLAY", k + "Rect", r);
			p.r = sherbet::mag::sanitize(sherbet::mag::rect{ r[0], r[1], r[2], r[3] });
			config.get("OVERLAY", k + "Anchor", p.anchor);
			p.anchor[0] = sherbet::mag::clamp01(p.anchor[0]);
			p.anchor[1] = sherbet::mag::clamp01(p.anchor[1]);
			config.get("OVERLAY", k + "Zoom", p.zoom);
			p.zoom = sherbet::mag::clamp_zoom(p.zoom);
			config.get("OVERLAY", k + "CapRes", p.cap_res);
			unsigned int key[sherbet::hotkey::kMaxKeys] = {};
			config.get("OVERLAY", k + "Key", key);
			p.key = sherbet::hotkey::sanitize(key);
			_sherbet_mag_presets.push_back(std::move(p));
		}
		_sherbet_mag_active_preset = -1;
		config.get("OVERLAY", "SherbetMagPresetActive", _sherbet_mag_active_preset);
		if (_sherbet_mag_active_preset < -1 || _sherbet_mag_active_preset >= count)
			_sherbet_mag_active_preset = -1;
	}
	// 손으로 고친 ini 가 23:99 여도 '절대 안 울리는' 상태가 되지 않게 여기서 자른다.
	sherbet::alarm::clamp_time(_sherbet_alarm_hour, _sherbet_alarm_min);
	// 광고알리미 간격이 0 이면 매 프레임 울린다 — 여기서 자른다(판정 쪽에서도 한 번 더 자른다).
	_sherbet_ad_interval = sherbet::adalarm::clamp_interval(_sherbet_ad_interval);
	_sherbet_afk_minutes = sherbet::afk::clamp_minutes(_sherbet_afk_minutes);
	config.get("OVERLAY", "SherbetSprayScale", _sherbet_spray_scale);
	config.get("OVERLAY", "SherbetSprayGapMs", _sherbet_spray_gap_ms);
	// 손으로 고친 ini 방어 — 배율 0 이면 궤적이 한 점으로 뭉치고, 간격이 0 이면 매 프레임
	// 구간이 끊겨 기록이 무의미해진다(기록기 쪽에서도 한 번 더 클램프한다).
	_sherbet_spray_scale = ImClamp(_sherbet_spray_scale, 0.05f, 10.0f);
	_sherbet_spray_gap_ms = ImClamp(_sherbet_spray_gap_ms, 50, 2000);
	// SHERBET: 잠금 화면 미리보기(판매자 확인용). 기본 꺼짐.
	config.get("OVERLAY", "SherbetLockPreview", _sherbet_lock_preview);
	// SHERBET(실험): 화면 이동 추정. **기본 꺼짐** — 유일하게 화면 픽셀을 읽는 기능이라
	// 켜지 않은 구매자는 리드백 비용을 한 푼도 내지 않아야 한다.
	config.get("OVERLAY", "SherbetMotionSpike", _sherbet_motion_on);
	config.get("OVERLAY", "SherbetMotionHud", _sherbet_motion_hud);
	config.get("OVERLAY", "SherbetMotionLag", _sherbet_motion_lag);
	// 보정 상한이 +1 인 이유: 링에 아직 안 적힌 '미래' 프레임의 마우스 값을 가리키게 된다.
	_sherbet_motion_lag = ImClamp(_sherbet_motion_lag, -2, 1);
	// SHERBET: 에임 트레이너. 손으로 고친 ini 방어 — 회전값이 0 이면 표적이 영영 안 움직이고
	// 난이도/시간 번호가 범위를 벗어나면 tuning_for 가 기본값으로 떨어져 조용히 다른 판이 된다.
	config.get("OVERLAY", "SherbetAimLevel", _sherbet_aim_level);
	config.get("OVERLAY", "SherbetAimDuration", _sherbet_aim_duration);
	config.get("OVERLAY", "SherbetAimMode", _sherbet_aim_mode);
	_sherbet_aim_mode = ImClamp(_sherbet_aim_mode, 0, sherbet::aim::kModeCount - 1);
	config.get("OVERLAY", "SherbetAimDpc", _sherbet_aim_dpc);
	config.get("OVERLAY", "SherbetAimFov", _sherbet_aim_fov);
	_sherbet_aim_level = ImClamp(_sherbet_aim_level, 0, sherbet::aim::kLevelCount - 1);
	_sherbet_aim_duration = ImClamp(_sherbet_aim_duration, 0, sherbet::aim::kDurationCount - 1);
	_sherbet_aim_dpc = ImClamp(_sherbet_aim_dpc, 0.002f, 0.200f);
	_sherbet_aim_fov = ImClamp(_sherbet_aim_fov, 40.0f, 120.0f);
	{
		// 최고 기록은 [난이도][시간][방식] 을 한 줄로 편다. 길이가 안 맞으면 통째로 버린다 —
		// 반쯤 읽으면 엉뚱한 칸에 남의 기록이 들어간다.
		// ⚠️ 방식이 생기면서 길이가 12 → 24 로 바뀌었다. 예전 키(12개)는 길이 검사에
		//    걸려 그냥 버려진다 — 개인 기록일 뿐이라 잃어도 되고, 억지로 옮기면
		//    자유/수평 중 어디에 넣을지 알 수 없어 엉뚱한 칸이 채워진다.
		std::vector<int> aim_best;
		config.get("OVERLAY", "SherbetAimBest", aim_best);
		constexpr std::size_t kBestCount = static_cast<std::size_t>(
			sherbet::aim::kLevelCount * sherbet::aim::kDurationCount * sherbet::aim::kModeCount);
		if (aim_best.size() == kBestCount)
			for (int li = 0; li < sherbet::aim::kLevelCount; ++li)
				for (int di = 0; di < sherbet::aim::kDurationCount; ++di)
					for (int mi = 0; mi < sherbet::aim::kModeCount; ++mi)
					{
						const std::size_t k = static_cast<std::size_t>(
							(li * sherbet::aim::kDurationCount + di) * sherbet::aim::kModeCount + mi);
						const int v = aim_best[k];
						_sherbet_aim_best[li][di][mi] = v > 0 ? v : 0;
					}
	}
	config.get("OVERLAY", "NoFontScaling", _no_font_scaling);
	config.get("OVERLAY", "ShowClock", _show_clock);
	config.get("OVERLAY", "ShowForceLoadEffectsButton", _show_force_load_effects_button);
	config.get("OVERLAY", "ShowFPS", _show_fps);
	config.get("OVERLAY", "ShowFrameTime", _show_frametime);
	config.get("OVERLAY", "ShowPresetName", _show_preset_name);
	// SHERBET: OSD 를 켬/끔 2단계로 단순화 — 예전 '오버레이일 때만'(값 2) 설정은 '항상'(1)으로 이관
	if (_show_clock > 1) _show_clock = 1;
	if (_show_fps > 1) _show_fps = 1;
	if (_show_frametime > 1) _show_frametime = 1;
	if (_show_preset_name > 1) _show_preset_name = 1;
	config.get("OVERLAY", "ShowScreenshotMessage", _show_screenshot_message);
	if (!global_config().get("OVERLAY", "TutorialProgress", _tutorial_index))
		config.get("OVERLAY", "TutorialProgress", _tutorial_index);
	config.get("OVERLAY", "VariableListHeight", _variable_editor_height);
	// SHERBET: 높이 0 으로 저장돼 세부 조절 패널이 사라진 구매자가 있었다(티켓 A19) — 바닥을 둔다.
	_variable_editor_height = sherbet::layout::clamp_variable_height(_variable_editor_height);
	config.get("OVERLAY", "VariableListUseTabs", _variable_editor_tabs);
	config.get("OVERLAY", "AutoSavePreset", _auto_save_preset);
	config.get("OVERLAY", "ShowPresetTransitionMessage", _show_preset_transition_message);

	{ std::string s; config.get("SHERBET", "ActiveTheme", s); if (!s.empty()) sherbet::set_active_theme(s.c_str());
	  config.get("SHERBET", "EffectFilter", _sherbet_effect_filter);
	  std::string fav; config.get("SHERBET", "Favorites", fav);
	  _sherbet_fav.clear();
	  for (size_t p = 0, e; p <= fav.size(); p = e + 1) { e = fav.find(',', p); if (e == std::string::npos) e = fav.size(); if (e > p) _sherbet_fav.insert(fav.substr(p, e - p)); }
	  // 커스텀 조준점 설정
	  config.get("SHERBET", "CrosshairOn", _sherbet_crosshair_on);
	  config.get("SHERBET", "CrosshairBuiltin", _sherbet_crosshair_builtin);
	  config.get("SHERBET", "CrosshairFile", _sherbet_crosshair_file);
	  config.get("SHERBET", "CrosshairSize", _sherbet_crosshair_size);
	  config.get("SHERBET", "CrosshairThick", _sherbet_crosshair_thick);
	  config.get("SHERBET", "CrosshairGap", _sherbet_crosshair_gap);
	  config.get("SHERBET", "CrosshairOpacity", _sherbet_crosshair_opacity);
	  config.get("SHERBET", "CrosshairOffset", _sherbet_crosshair_off);
	  config.get("SHERBET", "CrosshairColor", _sherbet_crosshair_col);
	  _sherbet_crosshair_dirty = true; // 로드 후 이미지 재로딩 예약
	  // 발로란트 조준점 — 설정 전체가 공유 코드 문자열 하나다(설계 §3.8).
	  // 코드가 망가져 있으면 파싱이 out 을 건드리지 않으므로 프로필은 전 기본값으로 남는다.
	  config.get("SHERBET", "ValOn", _sherbet_val_on);
	  config.get("SHERBET", "ValCode", _sherbet_val_code);
	  sherbet::crosshair::parse_code(_sherbet_val_code, _sherbet_val_profile);
	  config.get("SHERBET", "ValErrOn", _sherbet_val_err_on);
	  config.get("SHERBET", "ValMoveAccel", _sherbet_val_tune.move_accel);
	  config.get("SHERBET", "ValMoveDecel", _sherbet_val_tune.move_decel);
	  config.get("SHERBET", "ValDeadzone", _sherbet_val_tune.deadzone);
	  config.get("SHERBET", "ValWalkErrPx", _sherbet_val_tune.walk_err_px);
	  config.get("SHERBET", "ValRunErrPx", _sherbet_val_tune.run_err_px);
	  config.get("SHERBET", "ValWalkSpeed", _sherbet_val_tune.walk_speed);
	  config.get("SHERBET", "ValWalkKeyIsRun", _sherbet_val_tune.walk_key_means_run);
	  config.get("SHERBET", "ValFirePerShot", _sherbet_val_tune.fire_per_shot_px);
	  config.get("SHERBET", "ValFireMax", _sherbet_val_tune.fire_max_px);
	  config.get("SHERBET", "ValFireRate", _sherbet_val_tune.fire_rate_rpm);
	  config.get("SHERBET", "ValRecovery", _sherbet_val_tune.recovery_time);
	  config.get("SHERBET", "ValFadeDepth", _sherbet_val_tune.fade_depth);
	  config.get("SHERBET", "ValKeyFwd", _sherbet_val_key_fwd);
	  config.get("SHERBET", "ValKeyBack", _sherbet_val_key_back);
	  config.get("SHERBET", "ValKeyLeft", _sherbet_val_key_left);
	  config.get("SHERBET", "ValKeyRight", _sherbet_val_key_right);
	  config.get("SHERBET", "ValKeyWalk", _sherbet_val_key_walk);
	  config.get("SHERBET", "ValKeyPause", _sherbet_val_key_pause);
	  // 조준점 마켓 — 내 조준점 슬롯과 되돌리기 스냅샷. 인코딩/상한은 sherbet_xhmarket.hpp 가
	  // 전부 판정한다(맥에서 단위테스트되는 층). 여기서는 문자열 한 줄을 주고받을 뿐이다.
	  { std::string xh_locals;
	    config.get("SHERBET", "ValLocals", xh_locals);
	    _sherbet_xh_locals = sherbet::xhmarket::decode_locals(xh_locals);
	    _sherbet_xh_locals_dirty = true; // 설정을 다시 읽으면 카드도 다시 만든다
	    config.get("SHERBET", "ValUndoCode", _sherbet_xh_session.undo_code);
	    config.get("SHERBET", "ValAppliedId", _sherbet_xh_session.applied_id); }
	  // 커스텀 배경 이미지 설정(custompicture 기능 전용)
	  config.get("SHERBET", "BgOn", _sherbet_bg_on);
	  config.get("SHERBET", "BgFile", _sherbet_bg_file);
	  config.get("SHERBET", "BgOpacity", _sherbet_bg_opacity);
	  config.get("SHERBET", "BgDim", _sherbet_bg_dim);
	  _sherbet_bg_dirty = true; // 로드 후 이미지 재로딩 예약
	  config.get("SHERBET", "OffNoticeDismissed", _sherbet_off_dismissed);
	  config.get("SHERBET", "AutoFetchDone", _sherbet_autofetch_done); }

	ImGuiStyle &imgui_style = _imgui_context->Style;
	config.get("STYLE", "Alpha", imgui_style.Alpha);
	config.get("STYLE", "ChildRounding", imgui_style.ChildRounding);
	config.get("STYLE", "ColFPSText", _fps_col);
	config.get("STYLE", "EditorFont", _editor_font_path);
	config.get("STYLE", "EditorFontSize", _editor_font_size);
	config.get("STYLE", "EditorStyleIndex", _editor_style_index);
	config.get("STYLE", "Font", _font_path);
	config.get("STYLE", "FontSize", _font_size);
	config.get("STYLE", "FontScale", _imgui_context->Style.FontScaleMain);
	config.get("STYLE", "FPSScale", _fps_scale);
	config.get("STYLE", "FrameRounding", imgui_style.FrameRounding);
	config.get("STYLE", "GrabRounding", imgui_style.GrabRounding);
	config.get("STYLE", "LatinFont", _latin_font_path);
	config.get("STYLE", "PopupRounding", imgui_style.PopupRounding);
	config.get("STYLE", "ScrollbarRounding", imgui_style.ScrollbarRounding);
	config.get("STYLE", "StyleIndex", _style_index);
	config.get("STYLE", "TabRounding", imgui_style.TabRounding);
	config.get("STYLE", "WindowRounding", imgui_style.WindowRounding);
	config.get("STYLE", "HdrOverlayBrightness", _hdr_overlay_brightness);
	config.get("STYLE", "HdrOverlayOverwriteColorSpaceTo", reinterpret_cast<int &>(_hdr_overlay_overwrite_color_space));

	// For compatibility with older versions, set the alpha value if it is missing
	if (_fps_col[3] == 0.0f)
		_fps_col[3]  = 1.0f;

	load_custom_style();

	if (_imgui_context->SettingsLoaded)
		return;

	ImGuiContext *const backup_context = ImGui::GetCurrentContext();
	ImGui::SetCurrentContext(_imgui_context);

	// Call all pre-read handlers, before reading config data (since they affect state that is then updated in the read handlers below)
	for (ImGuiSettingsHandler &handler : _imgui_context->SettingsHandlers)
		if (handler.ReadInitFn)
			handler.ReadInitFn(_imgui_context, &handler);

	for (ImGuiSettingsHandler &handler : _imgui_context->SettingsHandlers)
	{
		if (std::vector<std::string> lines;
			config.get("OVERLAY", handler.TypeName, lines))
		{
			void *entry_data = nullptr;

			for (const std::string &line : lines)
			{
				if (line.empty())
					continue;

				if (line[0] == '[')
				{
					const size_t name_beg = line.find('[', 1) + 1;
					const size_t name_end = line.rfind(']');

					entry_data = handler.ReadOpenFn(_imgui_context, &handler, line.substr(name_beg, name_end - name_beg).c_str());
				}
				else
				{
					assert(entry_data != nullptr);
					handler.ReadLineFn(_imgui_context, &handler, entry_data, line.c_str());
				}
			}
		}
	}

	_imgui_context->SettingsLoaded = true;

	for (ImGuiSettingsHandler &handler : _imgui_context->SettingsHandlers)
		if (handler.ApplyAllFn)
			handler.ApplyAllFn(_imgui_context, &handler);

	ImGui::SetCurrentContext(backup_context);
}
void reshade::runtime::save_config_gui(ini_file &config) const
{
	config.set("INPUT", "KeyOverlay", _overlay_key_data);
	config.set("INPUT", "KeyFPS", _fps_key_data);
	config.set("INPUT", "KeyFrametime", _frametime_key_data);
	config.set("INPUT", "InputProcessing", _input_processing_mode);

#if RESHADE_LOCALIZATION
	config.set("OVERLAY", "Language", _selected_language);
#endif

	config.set("OVERLAY", "ClockFormat", _clock_format);
	config.set("OVERLAY", "SherbetOsdX", _sherbet_osd_x);
	config.set("OVERLAY", "SherbetOsdY", _sherbet_osd_y);
	config.set("OVERLAY", "SherbetOsdHorizontal", _sherbet_osd_horizontal);
	config.set("OVERLAY", "SherbetSprayLive", _sherbet_spray_live);
	config.set("OVERLAY", "SherbetSprayChart", _sherbet_spray_chart);
	config.set("OVERLAY", "SherbetSprayOverlay5", _sherbet_spray_overlay5);
	config.set("OVERLAY", "SherbetAlarmOn", _sherbet_alarm_on);
	config.set("OVERLAY", "SherbetAlarmHour", _sherbet_alarm_hour);
	config.set("OVERLAY", "SherbetAlarmMin", _sherbet_alarm_min);
	config.set("OVERLAY", "SherbetAlarmSecs", _sherbet_alarm_secs);
	config.set("OVERLAY", "SherbetAlarmText", _sherbet_alarm_text);
	config.set("OVERLAY", "SherbetImeOn", _sherbet_ime_on);
	config.set("OVERLAY", "SherbetImeKoreanOnChat", _sherbet_ime_korean_on_chat);
	config.set("OVERLAY", "SherbetImeShow", _sherbet_ime_show);
	config.set("OVERLAY", "SherbetImePos", _sherbet_ime_pos);
	config.set("OVERLAY", "SherbetImeWhisperOn", _sherbet_ime_whisper_on);
	config.set("OVERLAY", "SherbetImeWhisperArea", _sherbet_ime_whisper_area);
	config.set("INPUT", "SherbetImeChatKeys", _sherbet_ime_chat_keys.k);
	config.set("INPUT", "SherbetSideChatKey", _sherbet_side_chat_key);
	config.set("INPUT", "SherbetSideHotkey", _sherbet_side_key.k);
	config.set("OVERLAY", "SherbetSideDelay", _sherbet_side_delay_ms);
	config.set("OVERLAY", "SherbetSidePos", _sherbet_side_pos);
	config.set("OVERLAY", "SherbetAdOn", _sherbet_ad_on);
	config.set("OVERLAY", "SherbetAdInterval", _sherbet_ad_interval);
	config.set("OVERLAY", "SherbetAdSecs", _sherbet_ad_secs);
	config.set("OVERLAY", "SherbetAdText", _sherbet_ad_text);
	config.set("OVERLAY", "SherbetAfkOn", _sherbet_afk_on);
	config.set("OVERLAY", "SherbetAfkMinutes", _sherbet_afk_minutes);
	config.set("OVERLAY", "SherbetPhoneCursorOn", _sherbet_phone_on);
	config.set("OVERLAY", "SherbetAdShow", _sherbet_ad_show);
	config.set("OVERLAY", "SherbetAfkShow", _sherbet_afk_show);
	config.set("OVERLAY", "SherbetTimerPos", _sherbet_timer_pos);
	config.set("OVERLAY", "SherbetSettingsSeg", _sherbet_settings_seg);
	config.set("OVERLAY", "SherbetMagOn", _sherbet_mag_on);
	config.set("OVERLAY", "SherbetMagZoom", _sherbet_mag_zoom);
	config.set("OVERLAY", "SherbetMagOpacity", _sherbet_mag_opacity);
	{
		const float mr[4] = { _sherbet_mag_rect.x, _sherbet_mag_rect.y, _sherbet_mag_rect.w, _sherbet_mag_rect.h };
		config.set("OVERLAY", "SherbetMagRect", mr);
	}
	config.set("OVERLAY", "SherbetMagAnchor", _sherbet_mag_anchor);
	config.set("OVERLAY", "SherbetMagCapRes", _sherbet_mag_cap_res);
	// SHERBET: 돋보기 위치 프리셋 + 멀티키 단축키. 개수를 먼저 적는다 — 프리셋을 지워 개수가
	// 줄면 뒤쪽 번호 키가 ini 에 남지만, 읽을 때 개수까지만 읽으므로 되살아나지 않는다.
	config.set("INPUT", "SherbetKeyCrosshair", _sherbet_xh_key.k);
	config.set("SHERBET", "CrosshairLastMode", _sherbet_xh_last_mode);
	config.set("OVERLAY", "SherbetMagPresetCount", static_cast<int>(_sherbet_mag_presets.size()));
	for (size_t i = 0; i < _sherbet_mag_presets.size(); ++i)
	{
		const sherbet::mag::preset &p = _sherbet_mag_presets[i];
		const std::string k = "SherbetMagPreset" + std::to_string(i);
		config.set("OVERLAY", k + "Name", p.name);
		const float r[4] = { p.r.x, p.r.y, p.r.w, p.r.h };
		config.set("OVERLAY", k + "Rect", r);
		config.set("OVERLAY", k + "Anchor", p.anchor);
		config.set("OVERLAY", k + "Zoom", p.zoom);
		config.set("OVERLAY", k + "CapRes", p.cap_res);
		config.set("OVERLAY", k + "Key", p.key.k);
	}
	config.set("OVERLAY", "SherbetMagPresetActive", _sherbet_mag_active_preset);
	config.set("OVERLAY", "SherbetSprayScale", _sherbet_spray_scale);
	config.set("OVERLAY", "SherbetSprayGapMs", _sherbet_spray_gap_ms);
	config.set("OVERLAY", "SherbetLockPreview", _sherbet_lock_preview);
	config.set("OVERLAY", "SherbetMotionSpike", _sherbet_motion_on);
	config.set("OVERLAY", "SherbetMotionHud", _sherbet_motion_hud);
	config.set("OVERLAY", "SherbetMotionLag", _sherbet_motion_lag);
	// SHERBET: 에임 트레이너
	config.set("OVERLAY", "SherbetAimLevel", _sherbet_aim_level);
	config.set("OVERLAY", "SherbetAimDuration", _sherbet_aim_duration);
	config.set("OVERLAY", "SherbetAimMode", _sherbet_aim_mode);
	config.set("OVERLAY", "SherbetAimDpc", _sherbet_aim_dpc);
	config.set("OVERLAY", "SherbetAimFov", _sherbet_aim_fov);
	{
		std::vector<int> aim_best;
		aim_best.reserve(static_cast<std::size_t>(
			sherbet::aim::kLevelCount * sherbet::aim::kDurationCount * sherbet::aim::kModeCount));
		for (int li = 0; li < sherbet::aim::kLevelCount; ++li)
			for (int di = 0; di < sherbet::aim::kDurationCount; ++di)
				for (int mi = 0; mi < sherbet::aim::kModeCount; ++mi)
					aim_best.push_back(_sherbet_aim_best[li][di][mi]);
		config.set("OVERLAY", "SherbetAimBest", aim_best);
	}
	config.set("OVERLAY", "ShowClock", _show_clock);
	config.set("OVERLAY", "ShowForceLoadEffectsButton", _show_force_load_effects_button);
	config.set("OVERLAY", "ShowFPS", _show_fps);
	config.set("OVERLAY", "ShowFrameTime", _show_frametime);
	config.set("OVERLAY", "ShowPresetName", _show_preset_name);
	config.set("OVERLAY", "ShowScreenshotMessage", _show_screenshot_message);
	global_config().set("OVERLAY", "TutorialProgress", _tutorial_index);
	config.set("OVERLAY", "TutorialProgress", _tutorial_index);
	config.set("OVERLAY", "VariableListHeight", _variable_editor_height);
	config.set("OVERLAY", "VariableListUseTabs", _variable_editor_tabs);
	config.set("OVERLAY", "AutoSavePreset", _auto_save_preset);
	config.set("OVERLAY", "ShowPresetTransitionMessage", _show_preset_transition_message);

	// ⚠️ active 가 아니라 desired 를 저장한다. 서버 테마(deepdark 등)는 /content/me 도착 전엔
	// 적용될 수 없어 active 가 mint 인데, 그걸 저장하면 구매자가 고른 값이 영구 파괴된다.
	// (tools/sherbet_theme_state_test.cpp 가 이 계약을 못 박는다)
	config.set("SHERBET", "ActiveTheme", std::string(sherbet::desired_theme_id()));
	config.set("SHERBET", "EffectFilter", _sherbet_effect_filter);
	{ std::string fav; for (const std::string &s : _sherbet_fav) { if (!fav.empty()) fav += ','; fav += s; } config.set("SHERBET", "Favorites", fav); }
	config.set("SHERBET", "CrosshairOn", _sherbet_crosshair_on);
	config.set("SHERBET", "CrosshairBuiltin", _sherbet_crosshair_builtin);
	config.set("SHERBET", "CrosshairFile", _sherbet_crosshair_file);
	config.set("SHERBET", "CrosshairSize", _sherbet_crosshair_size);
	config.set("SHERBET", "CrosshairThick", _sherbet_crosshair_thick);
	config.set("SHERBET", "CrosshairGap", _sherbet_crosshair_gap);
	config.set("SHERBET", "CrosshairOpacity", _sherbet_crosshair_opacity);
	config.set("SHERBET", "CrosshairOffset", _sherbet_crosshair_off);
	config.set("SHERBET", "CrosshairColor", _sherbet_crosshair_col);
	config.set("SHERBET", "ValOn", _sherbet_val_on);
	config.set("SHERBET", "ValCode", _sherbet_val_code);
	config.set("SHERBET", "ValErrOn", _sherbet_val_err_on);
	config.set("SHERBET", "ValMoveAccel", _sherbet_val_tune.move_accel);
	config.set("SHERBET", "ValMoveDecel", _sherbet_val_tune.move_decel);
	config.set("SHERBET", "ValDeadzone", _sherbet_val_tune.deadzone);
	config.set("SHERBET", "ValWalkErrPx", _sherbet_val_tune.walk_err_px);
	config.set("SHERBET", "ValRunErrPx", _sherbet_val_tune.run_err_px);
	config.set("SHERBET", "ValWalkSpeed", _sherbet_val_tune.walk_speed);
	config.set("SHERBET", "ValWalkKeyIsRun", _sherbet_val_tune.walk_key_means_run);
	config.set("SHERBET", "ValFirePerShot", _sherbet_val_tune.fire_per_shot_px);
	config.set("SHERBET", "ValFireMax", _sherbet_val_tune.fire_max_px);
	config.set("SHERBET", "ValFireRate", _sherbet_val_tune.fire_rate_rpm);
	config.set("SHERBET", "ValRecovery", _sherbet_val_tune.recovery_time);
	config.set("SHERBET", "ValFadeDepth", _sherbet_val_tune.fade_depth);
	config.set("SHERBET", "ValKeyFwd", _sherbet_val_key_fwd);
	config.set("SHERBET", "ValKeyBack", _sherbet_val_key_back);
	config.set("SHERBET", "ValKeyLeft", _sherbet_val_key_left);
	config.set("SHERBET", "ValKeyRight", _sherbet_val_key_right);
	config.set("SHERBET", "ValKeyWalk", _sherbet_val_key_walk);
	config.set("SHERBET", "ValKeyPause", _sherbet_val_key_pause);
	config.set("SHERBET", "ValLocals", sherbet::xhmarket::encode_locals(_sherbet_xh_locals));
	config.set("SHERBET", "ValUndoCode", _sherbet_xh_session.undo_code);
	config.set("SHERBET", "ValAppliedId", _sherbet_xh_session.applied_id);
	config.set("SHERBET", "BgOn", _sherbet_bg_on);
	config.set("SHERBET", "BgFile", _sherbet_bg_file);
	config.set("SHERBET", "BgOpacity", _sherbet_bg_opacity);
	config.set("SHERBET", "BgDim", _sherbet_bg_dim);
	config.set("SHERBET", "OffNoticeDismissed", _sherbet_off_dismissed);
	config.set("SHERBET", "AutoFetchDone", _sherbet_autofetch_done);

	const ImGuiStyle &imgui_style = _imgui_context->Style;
	config.set("STYLE", "Alpha", imgui_style.Alpha);
	config.set("STYLE", "ChildRounding", imgui_style.ChildRounding);
	config.set("STYLE", "ColFPSText", _fps_col);
	config.set("STYLE", "EditorFont", _editor_font_path);
	config.set("STYLE", "EditorFontSize", _editor_font_size);
	config.set("STYLE", "EditorStyleIndex", _editor_style_index);
	config.set("STYLE", "Font", _font_path);
	config.set("STYLE", "FontSize", _font_size);
	config.set("STYLE", "FontScale", _imgui_context->Style.FontScaleMain);
	config.set("STYLE", "FPSScale", _fps_scale);
	config.set("STYLE", "FrameRounding", imgui_style.FrameRounding);
	config.set("STYLE", "GrabRounding", imgui_style.GrabRounding);
	config.set("STYLE", "LatinFont", _latin_font_path);
	config.set("STYLE", "PopupRounding", imgui_style.PopupRounding);
	config.set("STYLE", "ScrollbarRounding", imgui_style.ScrollbarRounding);
	config.set("STYLE", "StyleIndex", _style_index);
	config.set("STYLE", "TabRounding", imgui_style.TabRounding);
	config.set("STYLE", "WindowRounding", imgui_style.WindowRounding);
	config.set("STYLE", "HdrOverlayBrightness", _hdr_overlay_brightness);
	config.set("STYLE", "HdrOverlayOverwriteColorSpaceTo", static_cast<int>(_hdr_overlay_overwrite_color_space));

	// Do not save custom style colors by default, only when actually used and edited

	ImGuiContext *const backup_context = ImGui::GetCurrentContext();
	ImGui::SetCurrentContext(_imgui_context);

	for (ImGuiSettingsHandler &handler : _imgui_context->SettingsHandlers)
	{
		ImGuiTextBuffer buffer;
		handler.WriteAllFn(_imgui_context, &handler, &buffer);

		std::vector<std::string> lines;
		for (int i = 0, offset = 0; i < buffer.size(); ++i)
		{
			if (buffer[i] == '\n')
			{
				lines.emplace_back(buffer.c_str() + offset, i - offset);
				offset = i + 1;
			}
		}

		if (!lines.empty())
			config.set("OVERLAY", handler.TypeName, lines);
	}

	ImGui::SetCurrentContext(backup_context);
}

void reshade::runtime::load_custom_style()
{
	const ini_file &config = ini_file::load_cache(_config_path);

	ImVec4 *const colors = _imgui_context->Style.Colors;
	switch (_style_index)
	{
	case 0:
		ImGui::StyleColorsDark(&_imgui_context->Style);
		break;
	case 1:
		ImGui::StyleColorsLight(&_imgui_context->Style);
		break;
	case 2:
		colors[ImGuiCol_Text] = ImVec4(0.862745f, 0.862745f, 0.862745f, 1.00f);
		colors[ImGuiCol_TextDisabled] = ImVec4(0.862745f, 0.862745f, 0.862745f, 0.58f);
		colors[ImGuiCol_WindowBg] = ImVec4(0.117647f, 0.117647f, 0.117647f, 1.00f);
		colors[ImGuiCol_ChildBg] = ImVec4(0.156863f, 0.156863f, 0.156863f, 0.00f);
		colors[ImGuiCol_Border] = ImVec4(0.862745f, 0.862745f, 0.862745f, 0.30f);
		colors[ImGuiCol_FrameBg] = ImVec4(0.156863f, 0.156863f, 0.156863f, 1.00f);
		colors[ImGuiCol_FrameBgHovered] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.470588f);
		colors[ImGuiCol_FrameBgActive] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.588235f);
		colors[ImGuiCol_TitleBg] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.45f);
		colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.35f);
		colors[ImGuiCol_TitleBgActive] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.58f);
		colors[ImGuiCol_MenuBarBg] = ImVec4(0.156863f, 0.156863f, 0.156863f, 0.57f);
		colors[ImGuiCol_ScrollbarBg] = ImVec4(0.156863f, 0.156863f, 0.156863f, 1.00f);
		colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.31f);
		colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.78f);
		colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.392157f, 0.588235f, 0.941176f, 1.00f);
		colors[ImGuiCol_PopupBg] = ImVec4(0.117647f, 0.117647f, 0.117647f, 0.92f);
		colors[ImGuiCol_CheckMark] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.80f);
		colors[ImGuiCol_SliderGrab] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.784314f);
		colors[ImGuiCol_SliderGrabActive] = ImVec4(0.392157f, 0.588235f, 0.941176f, 1.00f);
		colors[ImGuiCol_Button] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.44f);
		colors[ImGuiCol_ButtonHovered] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.86f);
		colors[ImGuiCol_ButtonActive] = ImVec4(0.392157f, 0.588235f, 0.941176f, 1.00f);
		colors[ImGuiCol_Header] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.76f);
		colors[ImGuiCol_HeaderHovered] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.86f);
		colors[ImGuiCol_HeaderActive] = ImVec4(0.392157f, 0.588235f, 0.941176f, 1.00f);
		colors[ImGuiCol_Separator] = ImVec4(0.862745f, 0.862745f, 0.862745f, 0.32f);
		colors[ImGuiCol_SeparatorHovered] = ImVec4(0.862745f, 0.862745f, 0.862745f, 0.78f);
		colors[ImGuiCol_SeparatorActive] = ImVec4(0.862745f, 0.862745f, 0.862745f, 1.00f);
		colors[ImGuiCol_ResizeGrip] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.20f);
		colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.78f);
		colors[ImGuiCol_ResizeGripActive] = ImVec4(0.392157f, 0.588235f, 0.941176f, 1.00f);
		colors[ImGuiCol_Tab] = colors[ImGuiCol_Button];
		colors[ImGuiCol_TabSelected] = colors[ImGuiCol_ButtonActive];
		colors[ImGuiCol_TabSelectedOverline] = colors[ImGuiCol_ButtonActive];
		colors[ImGuiCol_TabHovered] = colors[ImGuiCol_ButtonHovered];
		colors[ImGuiCol_TabDimmed] = ImLerp(colors[ImGuiCol_Tab], colors[ImGuiCol_TitleBg], 0.80f);
		colors[ImGuiCol_TabDimmedSelected] = ImLerp(colors[ImGuiCol_TabSelected], colors[ImGuiCol_TitleBg], 0.40f);
		colors[ImGuiCol_TabDimmedSelectedOverline] = colors[ImGuiCol_TabDimmedSelected];
		colors[ImGuiCol_DockingPreview] = colors[ImGuiCol_Header] * ImVec4(1.0f, 1.0f, 1.0f, 0.7f);
		colors[ImGuiCol_DockingEmptyBg] = ImVec4(0.20f, 0.20f, 0.20f, 1.00f);
		colors[ImGuiCol_PlotLines] = ImVec4(0.862745f, 0.862745f, 0.862745f, 0.63f);
		colors[ImGuiCol_PlotLinesHovered] = ImVec4(0.392157f, 0.588235f, 0.941176f, 1.00f);
		colors[ImGuiCol_PlotHistogram] = ImVec4(0.862745f, 0.862745f, 0.862745f, 0.63f);
		colors[ImGuiCol_PlotHistogramHovered] = ImVec4(0.392157f, 0.588235f, 0.941176f, 1.00f);
		colors[ImGuiCol_TextSelectedBg] = ImVec4(0.392157f, 0.588235f, 0.941176f, 0.43f);
		break;
	case 5:
		colors[ImGuiCol_Text] = ImColor(0xff969483);
		colors[ImGuiCol_TextDisabled] = ImColor(0xff756e58);
		colors[ImGuiCol_WindowBg] = ImColor(0xff362b00);
		colors[ImGuiCol_ChildBg] = ImColor();
		colors[ImGuiCol_PopupBg] = ImColor(0xfc362b00); // Customized
		colors[ImGuiCol_Border] = ImColor(0xff423607);
		colors[ImGuiCol_BorderShadow] = ImColor();
		colors[ImGuiCol_FrameBg] = ImColor(0xfc423607); // Customized
		colors[ImGuiCol_FrameBgHovered] = ImColor(0xff423607);
		colors[ImGuiCol_FrameBgActive] = ImColor(0xff423607);
		colors[ImGuiCol_TitleBg] = ImColor(0xff362b00);
		colors[ImGuiCol_TitleBgActive] = ImColor(0xff362b00);
		colors[ImGuiCol_TitleBgCollapsed] = ImColor(0xff362b00);
		colors[ImGuiCol_MenuBarBg] = ImColor(0xff423607);
		colors[ImGuiCol_ScrollbarBg] = ImColor(0xff362b00);
		colors[ImGuiCol_ScrollbarGrab] = ImColor(0xff423607);
		colors[ImGuiCol_ScrollbarGrabHovered] = ImColor(0xff423607);
		colors[ImGuiCol_ScrollbarGrabActive] = ImColor(0xff423607);
		colors[ImGuiCol_CheckMark] = ImColor(0xff756e58);
		colors[ImGuiCol_SliderGrab] = ImColor(0xff5e5025); // Customized
		colors[ImGuiCol_SliderGrabActive] = ImColor(0xff5e5025); // Customized
		colors[ImGuiCol_Button] = ImColor(0xff423607);
		colors[ImGuiCol_ButtonHovered] = ImColor(0xff423607);
		colors[ImGuiCol_ButtonActive] = ImColor(0xff362b00);
		colors[ImGuiCol_Header] = ImColor(0xff423607);
		colors[ImGuiCol_HeaderHovered] = ImColor(0xff423607);
		colors[ImGuiCol_HeaderActive] = ImColor(0xff423607);
		colors[ImGuiCol_Separator] = ImColor(0xff423607);
		colors[ImGuiCol_SeparatorHovered] = ImColor(0xff423607);
		colors[ImGuiCol_SeparatorActive] = ImColor(0xff423607);
		colors[ImGuiCol_ResizeGrip] = ImColor(0xff423607);
		colors[ImGuiCol_ResizeGripHovered] = ImColor(0xff423607);
		colors[ImGuiCol_ResizeGripActive] = ImColor(0xff756e58);
		colors[ImGuiCol_Tab] = ImColor(0xff362b00);
		colors[ImGuiCol_TabHovered] = ImColor(0xff423607);
		colors[ImGuiCol_TabSelected] = ImColor(0xff423607);
		colors[ImGuiCol_TabSelectedOverline] = ImColor(0xff423607);
		colors[ImGuiCol_TabDimmed] = ImColor(0xff362b00);
		colors[ImGuiCol_TabDimmedSelected] = ImColor(0xff423607);
		colors[ImGuiCol_TabDimmedSelectedOverline] = ImColor(0xff423607);
		colors[ImGuiCol_DockingPreview] = ImColor(0xee837b65); // Customized
		colors[ImGuiCol_DockingEmptyBg] = ImColor();
		colors[ImGuiCol_PlotLines] = ImColor(0xff756e58);
		colors[ImGuiCol_PlotLinesHovered] = ImColor(0xff756e58);
		colors[ImGuiCol_PlotHistogram] = ImColor(0xff756e58);
		colors[ImGuiCol_PlotHistogramHovered] = ImColor(0xff756e58);
		colors[ImGuiCol_TextSelectedBg] = ImColor(0xff756e58);
		colors[ImGuiCol_DragDropTarget] = ImColor(0xff756e58);
		colors[ImGuiCol_NavCursor] = ImColor();
		colors[ImGuiCol_NavWindowingHighlight] = ImColor(0xee969483); // Customized
		colors[ImGuiCol_NavWindowingDimBg] = ImColor(0x20e3f6fd); // Customized
		colors[ImGuiCol_ModalWindowDimBg] = ImColor(0x20e3f6fd); // Customized
		break;
	case 6:
		colors[ImGuiCol_Text] = ImColor(0xff837b65);
		colors[ImGuiCol_TextDisabled] = ImColor(0xffa1a193);
		colors[ImGuiCol_WindowBg] = ImColor(0xffe3f6fd);
		colors[ImGuiCol_ChildBg] = ImColor();
		colors[ImGuiCol_PopupBg] = ImColor(0xfce3f6fd); // Customized
		colors[ImGuiCol_Border] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_BorderShadow] = ImColor();
		colors[ImGuiCol_FrameBg] = ImColor(0xfcd5e8ee); // Customized
		colors[ImGuiCol_FrameBgHovered] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_FrameBgActive] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_TitleBg] = ImColor(0xffe3f6fd);
		colors[ImGuiCol_TitleBgActive] = ImColor(0xffe3f6fd);
		colors[ImGuiCol_TitleBgCollapsed] = ImColor(0xffe3f6fd);
		colors[ImGuiCol_MenuBarBg] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_ScrollbarBg] = ImColor(0xffe3f6fd);
		colors[ImGuiCol_ScrollbarGrab] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_ScrollbarGrabHovered] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_ScrollbarGrabActive] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_CheckMark] = ImColor(0xffa1a193);
		colors[ImGuiCol_SliderGrab] = ImColor(0xffc3d3d9); // Customized
		colors[ImGuiCol_SliderGrabActive] = ImColor(0xffc3d3d9); // Customized
		colors[ImGuiCol_Button] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_ButtonHovered] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_ButtonActive] = ImColor(0xffe3f6fd);
		colors[ImGuiCol_Header] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_HeaderHovered] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_HeaderActive] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_Separator] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_SeparatorHovered] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_SeparatorActive] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_ResizeGrip] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_ResizeGripHovered] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_ResizeGripActive] = ImColor(0xffa1a193);
		colors[ImGuiCol_Tab] = ImColor(0xffe3f6fd);
		colors[ImGuiCol_TabHovered] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_TabSelected] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_TabSelectedOverline] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_TabDimmed] = ImColor(0xffe3f6fd);
		colors[ImGuiCol_TabDimmedSelected] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_TabDimmedSelectedOverline] = ImColor(0xffd5e8ee);
		colors[ImGuiCol_DockingPreview] = ImColor(0xeea1a193); // Customized
		colors[ImGuiCol_DockingEmptyBg] = ImColor();
		colors[ImGuiCol_PlotLines] = ImColor(0xffa1a193);
		colors[ImGuiCol_PlotLinesHovered] = ImColor(0xffa1a193);
		colors[ImGuiCol_PlotHistogram] = ImColor(0xffa1a193);
		colors[ImGuiCol_PlotHistogramHovered] = ImColor(0xffa1a193);
		colors[ImGuiCol_TextSelectedBg] = ImColor(0xffa1a193);
		colors[ImGuiCol_DragDropTarget] = ImColor(0xffa1a193);
		colors[ImGuiCol_NavCursor] = ImColor();
		colors[ImGuiCol_NavWindowingHighlight] = ImColor(0xee837b65); // Customized
		colors[ImGuiCol_NavWindowingDimBg] = ImColor(0x20362b00); // Customized
		colors[ImGuiCol_ModalWindowDimBg] = ImColor(0x20362b00); // Customized
		break;
	default:
		for (ImGuiCol i = 0; i < ImGuiCol_COUNT; i++)
			config.get("STYLE", ImGui::GetStyleColorName(i), (float(&)[4])colors[i]);
		break;
	}

	switch (_editor_style_index)
	{
	case 0: // Dark
		_editor_palette[imgui::code_editor::color_default] = 0xffffffff;
		_editor_palette[imgui::code_editor::color_keyword] = 0xffd69c56;
		_editor_palette[imgui::code_editor::color_number_literal] = 0xff00ff00;
		_editor_palette[imgui::code_editor::color_string_literal] = 0xff7070e0;
		_editor_palette[imgui::code_editor::color_punctuation] = 0xffffffff;
		_editor_palette[imgui::code_editor::color_preprocessor] = 0xff409090;
		_editor_palette[imgui::code_editor::color_identifier] = 0xffaaaaaa;
		_editor_palette[imgui::code_editor::color_known_identifier] = 0xff9bc64d;
		_editor_palette[imgui::code_editor::color_preprocessor_identifier] = 0xffc040a0;
		_editor_palette[imgui::code_editor::color_comment] = 0xff206020;
		_editor_palette[imgui::code_editor::color_multiline_comment] = 0xff406020;
		_editor_palette[imgui::code_editor::color_background] = 0xff101010;
		_editor_palette[imgui::code_editor::color_cursor] = 0xffe0e0e0;
		_editor_palette[imgui::code_editor::color_selection] = 0x80a06020;
		_editor_palette[imgui::code_editor::color_error_marker] = 0x800020ff;
		_editor_palette[imgui::code_editor::color_warning_marker] = 0x8000ffff;
		_editor_palette[imgui::code_editor::color_line_number] = 0xff707000;
		_editor_palette[imgui::code_editor::color_current_line_fill] = 0x40000000;
		_editor_palette[imgui::code_editor::color_current_line_fill_inactive] = 0x40808080;
		_editor_palette[imgui::code_editor::color_current_line_edge] = 0x40a0a0a0;
		break;
	case 1: // Light
		_editor_palette[imgui::code_editor::color_default] = 0xff000000;
		_editor_palette[imgui::code_editor::color_keyword] = 0xffff0c06;
		_editor_palette[imgui::code_editor::color_number_literal] = 0xff008000;
		_editor_palette[imgui::code_editor::color_string_literal] = 0xff2020a0;
		_editor_palette[imgui::code_editor::color_punctuation] = 0xff000000;
		_editor_palette[imgui::code_editor::color_preprocessor] = 0xff409090;
		_editor_palette[imgui::code_editor::color_identifier] = 0xff404040;
		_editor_palette[imgui::code_editor::color_known_identifier] = 0xff606010;
		_editor_palette[imgui::code_editor::color_preprocessor_identifier] = 0xffc040a0;
		_editor_palette[imgui::code_editor::color_comment] = 0xff205020;
		_editor_palette[imgui::code_editor::color_multiline_comment] = 0xff405020;
		_editor_palette[imgui::code_editor::color_background] = 0xffffffff;
		_editor_palette[imgui::code_editor::color_cursor] = 0xff000000;
		_editor_palette[imgui::code_editor::color_selection] = 0x80600000;
		_editor_palette[imgui::code_editor::color_error_marker] = 0xa00010ff;
		_editor_palette[imgui::code_editor::color_warning_marker] = 0x8000ffff;
		_editor_palette[imgui::code_editor::color_line_number] = 0xff505000;
		_editor_palette[imgui::code_editor::color_current_line_fill] = 0x40000000;
		_editor_palette[imgui::code_editor::color_current_line_fill_inactive] = 0x40808080;
		_editor_palette[imgui::code_editor::color_current_line_edge] = 0x40000000;
		break;
	case 3: // Solarized Dark
		_editor_palette[imgui::code_editor::color_default] = 0xff969483;
		_editor_palette[imgui::code_editor::color_keyword] = 0xff0089b5;
		_editor_palette[imgui::code_editor::color_number_literal] = 0xff98a12a;
		_editor_palette[imgui::code_editor::color_string_literal] = 0xff98a12a;
		_editor_palette[imgui::code_editor::color_punctuation] = 0xff969483;
		_editor_palette[imgui::code_editor::color_preprocessor] = 0xff164bcb;
		_editor_palette[imgui::code_editor::color_identifier] = 0xff969483;
		_editor_palette[imgui::code_editor::color_known_identifier] = 0xff969483;
		_editor_palette[imgui::code_editor::color_preprocessor_identifier] = 0xffc4716c;
		_editor_palette[imgui::code_editor::color_comment] = 0xff756e58;
		_editor_palette[imgui::code_editor::color_multiline_comment] = 0xff756e58;
		_editor_palette[imgui::code_editor::color_background] = 0xff362b00;
		_editor_palette[imgui::code_editor::color_cursor] = 0xff969483;
		_editor_palette[imgui::code_editor::color_selection] = 0xa0756e58;
		_editor_palette[imgui::code_editor::color_error_marker] = 0x7f2f32dc;
		_editor_palette[imgui::code_editor::color_warning_marker] = 0x7f0089b5;
		_editor_palette[imgui::code_editor::color_line_number] = 0xff756e58;
		_editor_palette[imgui::code_editor::color_current_line_fill] = 0x7f423607;
		_editor_palette[imgui::code_editor::color_current_line_fill_inactive] = 0x7f423607;
		_editor_palette[imgui::code_editor::color_current_line_edge] = 0x7f423607;
		break;
	case 4: // Solarized Light
		_editor_palette[imgui::code_editor::color_default] = 0xff837b65;
		_editor_palette[imgui::code_editor::color_keyword] = 0xff0089b5;
		_editor_palette[imgui::code_editor::color_number_literal] = 0xff98a12a;
		_editor_palette[imgui::code_editor::color_string_literal] = 0xff98a12a;
		_editor_palette[imgui::code_editor::color_punctuation] = 0xff756e58;
		_editor_palette[imgui::code_editor::color_preprocessor] = 0xff164bcb;
		_editor_palette[imgui::code_editor::color_identifier] = 0xff837b65;
		_editor_palette[imgui::code_editor::color_known_identifier] = 0xff837b65;
		_editor_palette[imgui::code_editor::color_preprocessor_identifier] = 0xffc4716c;
		_editor_palette[imgui::code_editor::color_comment] = 0xffa1a193;
		_editor_palette[imgui::code_editor::color_multiline_comment] = 0xffa1a193;
		_editor_palette[imgui::code_editor::color_background] = 0xffe3f6fd;
		_editor_palette[imgui::code_editor::color_cursor] = 0xff837b65;
		_editor_palette[imgui::code_editor::color_selection] = 0x60a1a193;
		_editor_palette[imgui::code_editor::color_error_marker] = 0x7f2f32dc;
		_editor_palette[imgui::code_editor::color_warning_marker] = 0x7f0089b5;
		_editor_palette[imgui::code_editor::color_line_number] = 0xffa1a193;
		_editor_palette[imgui::code_editor::color_current_line_fill] = 0x7fd5e8ee;
		_editor_palette[imgui::code_editor::color_current_line_fill_inactive] = 0x7fd5e8ee;
		_editor_palette[imgui::code_editor::color_current_line_edge] = 0x7fd5e8ee;
		break;
	case 2:
	default:
		ImVec4 value;
		for (ImGuiCol i = 0; i < imgui::code_editor::color_palette_max; i++)
			value = ImGui::ColorConvertU32ToFloat4(_editor_palette[i]), // Get default value first
			config.get("STYLE",  imgui::code_editor::get_palette_color_name(i), (float(&)[4])value),
			_editor_palette[i] = ImGui::ColorConvertFloat4ToU32(value);
		break;
	}
}
void reshade::runtime::save_custom_style() const
{
	ini_file &config = ini_file::load_cache(_config_path);

	if (_style_index == 3 || _style_index == 4) // Custom Simple, Custom Advanced
	{
		for (ImGuiCol i = 0; i < ImGuiCol_COUNT; i++)
			config.set("STYLE", ImGui::GetStyleColorName(i), (const float(&)[4])_imgui_context->Style.Colors[i]);
	}

	if (_editor_style_index == 2) // Custom
	{
		ImVec4 value;
		for (ImGuiCol i = 0; i < imgui::code_editor::color_palette_max; i++)
			value = ImGui::ColorConvertU32ToFloat4(_editor_palette[i]),
			config.set("STYLE",  imgui::code_editor::get_palette_color_name(i), (const float(&)[4])value);
	}
}

#ifdef SHERBET_UI_HARNESS
// 개발용 화면 점검 장치. SHERBET_UI_HARNESS 를 정의한 시험 빌드에만 들어간다(배포 빌드에는 없다).
// 게임 없이 오버레이를 조작하고 화면을 찍으려고 DLL 옆 uih_cmd.txt 의 명령을 한 줄씩 실행한다:
//   open / close / tab N / mseg N / sseg N / scroll Y / mouse X Y / mouse off / down / up / wheel D
//   theme ID / shot 이름 / wait 프레임수
// 다 실행하면 uih_done.txt 를 만든다(바깥 스크립트가 그걸 보고 다음 명령을 쓴다).
struct sherbet_uih_state
{
	std::vector<std::string> queue;
	int wait = 0;
	bool busy = false;
	bool mouse_on = false, mouse_down = false;
	float mouse_x = 0.0f, mouse_y = 0.0f, wheel = 0.0f;
	float scroll = -1.0f;
	int scroll_frames = 0;
	int trace = 0; // 남은 프레임 동안 내용 스크롤 위치를 uih_trace.txt 에 적는다
};
static sherbet_uih_state s_uih;
#endif

// SHERBET: 큰 메뉴를 닫으면 잠깐 남아서 사라진다. 남은 시간(초) — 0 이면 연출 없음.
// ⚠️ 닫는 순간 _show_overlay 는 바로 false 가 된다(게임 입력·커서는 그 프레임에 돌아간다).
//    남아 있는 창은 그림일 뿐이라 입력을 주지 않는다. 닫기를 늦추면 그동안 누른 이동 키를 게임이 못 받는다.
static float s_sherbet_closing = 0.0f;
static constexpr float kSherbetCloseSec = 0.13f;

void reshade::runtime::draw_gui()
{
	assert(_is_initialized);

	bool show_overlay = _show_overlay;
	api::input_source show_overlay_source = _imgui_context->NavInputSource == ImGuiInputSource_Mouse ? api::input_source::mouse : api::input_source::keyboard;

	if (_input != nullptr)
	{
		// SHERBET: 한글 키밀림 방지 설정을 입력 쪽에 넘긴다. ⚠️ 여기는 early-out **위**라 메뉴가 닫혀 있어도 매 프레임 돈다.
		// ⚠️ 유료 기능(imefix) — 잠겨 있으면 켜 둔 설정이 남아 있어도 입력기를 건드리지 않는다.
		const bool ime_active = _sherbet_ime_on && sherbet_feature_unlocked("imefix");
		_input->sherbet_ime_config(ime_active, _sherbet_ime_chat_keys.k, sherbet::ime::kMaxChatKeys, _sherbet_ime_korean_on_chat);
		_input->sherbet_ime_whisper_config(ime_active && _sherbet_ime_whisper_on, _sherbet_ime_whisper_area);
		// 귓속말 창을 마우스(X)로 닫으면 Esc 도 Enter 도 안 온다 — 게임으로 돌아와 이동 키를 길게 누르면 영문으로 돌린다.
		// 귓속말 중일 때만 본다. 아니면 재던 것을 지우고 끝난다(키 상태도 시계도 안 읽는다).
		if (_input->sherbet_ime_whisper_active())
		{
			const bool ime_mv[sherbet::ime::kMoveKeys] = {
				_input->is_key_down('W'), _input->is_key_down('A'), _input->is_key_down('S'), _input->is_key_down('D') };
			if (sherbet::ime::moved_out_of_whisper(_sherbet_ime_move_hold,
					std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),
					!_input->is_blocking_keyboard_input(), ime_mv))
				_input->sherbet_ime_request_english();
		}
		else
		{
			_sherbet_ime_move_hold = sherbet::ime::move_hold();
		}
		// 다른 프로그램(카톡 등)에서 한/영을 바꾸고 돌아와도 게임으로 오면 영문. 입력기 상태는 앱끼리 같이 바뀐다.
		// 처음 켜졌을 때도 여기서 한 번 걸린다(_sherbet_ime_was_fg 초기값 false) — 게임은 영문으로 시작한다.
		{
			const bool ime_fg = GetForegroundWindow() == static_cast<HWND>(get_hwnd());
			if (ime_fg && !_sherbet_ime_was_fg && ime_active)
				_input->sherbet_ime_request_english();
			_sherbet_ime_was_fg = ime_fg;
		}

		// SHERBET: /content/me(산 기능·사이드공지 문장·테마)를 **early-out 위에서** 반영한다. 메뉴 그리는 곳에만 있으면
		// 게임을 켜고 메뉴를 한 번 열기 전까진 산 기능이 전부 잠긴 것으로 보여 사이드공지 단축키가 안 먹었다(정렬 실측).
		// 시작 때 읽은 캐시도, 시작 verify 뒤 페치도 도착하는 대로 바로 들어간다. ImGui 를 안 쓰는 갱신이라 컨텍스트 무관.
		{ std::string content; if (_sherbet_auth.take_content(content)) sherbet::apply_content(content); }

		// SHERBET: 사이드공지 — 채팅으로 올리기 시간표. 메뉴가 **닫힌 뒤에** 키를 보내야 하므로 early-out 위에서 돈다.
		sherbet_side_tick();

		// SHERBET: 휴대폰 커서 — K 로 휴대폰을 열면 왼쪽 Alt 를 대신 누른다. 누르는 순간은 메뉴가 닫힌 게임 중이라 early-out 위에서 돈다.
		sherbet_phone_tick();

		if (_show_overlay && !_ignore_shortcuts && _input->is_key_pressed(input::key_escape) &&
			(_input_processing_mode == 2 || (_input_processing_mode == 1 && (_imgui_context->IO.WantCaptureMouse || _imgui_context->IO.WantCaptureKeyboard))) && !_imgui_context->IO.NavVisible)
			show_overlay = false; // Close when pressing the escape button, input focus is on the overlay and not currently navigating with the keyboard
		else if (!_ignore_shortcuts && _input->is_key_pressed(_overlay_key_data, _force_shortcut_modifiers) && _imgui_context->ActiveId == 0)
			show_overlay = !_show_overlay;
		// SHERBET: 사이드공지 단축키 — 게임 중이면 작은 창으로 열고, 작은 창이 떠 있으면 닫는다(입력칸에 치는 중이어도).
		// 큰 메뉴에서 입력칸에 치는 중일 땐(ActiveId) 그 글자일 수 있으니 무시한다.
		else if ((!_show_overlay || _sherbet_side_quick || _imgui_context->ActiveId == 0) && sherbet_side_any_unlocked() &&
			sherbet::hotkey::triggered(_sherbet_side_key,
				// 판정은 조준점·돋보기 프리셋과 같은 멀티키 규칙(sherbet_hotkey.hpp). 수정키는 왼쪽/오른쪽 다 본다.
				[this](unsigned int vk) {
					switch (vk)
					{
					case sherbet::hotkey::kShift: return _input->is_key_down(0x10) || _input->is_key_down(0xA0) || _input->is_key_down(0xA1);
					case sherbet::hotkey::kCtrl:  return _input->is_key_down(0x11) || _input->is_key_down(0xA2) || _input->is_key_down(0xA3);
					case sherbet::hotkey::kAlt:   return _input->is_key_down(0x12) || _input->is_key_down(0xA4) || _input->is_key_down(0xA5);
					default:                      return _input->is_key_down(vk);
					}
				},
				[this](unsigned int vk) {
					switch (vk)
					{
					case sherbet::hotkey::kShift: return _input->is_key_pressed(0x10) || _input->is_key_pressed(0xA0) || _input->is_key_pressed(0xA1);
					case sherbet::hotkey::kCtrl:  return _input->is_key_pressed(0x11) || _input->is_key_pressed(0xA2) || _input->is_key_pressed(0xA3);
					case sherbet::hotkey::kAlt:   return _input->is_key_pressed(0x12) || _input->is_key_pressed(0xA4) || _input->is_key_pressed(0xA5);
					default:                      return _input->is_key_pressed(vk);
					}
				}))
		{
			if (_show_overlay && _sherbet_side_quick)
			{
				show_overlay = false;
			}
			else
			{
				show_overlay = true;
				_sherbet_side_quick = true;
				_sherbet_side_focus = true;
				_sherbet_side_query[0] = '\0';
				_sherbet_side_sel = 0;
				// 윈도우가 영문이어도 한글로 친다(닫으면 원래대로). 렉카만 있으면 검색칸이 없어 바꿀 필요가 없다.
				if (sherbet_feature_unlocked("sidenotice_police") || sherbet_feature_unlocked("sidenotice_sec"))
					_input->sherbet_ime_request_korean();
			}
		}
		if (_sherbet_side_close) // 창 안에서 고른 뒤(올리기·복사·Esc) 한 프레임 늦게 닫는다
		{
			_sherbet_side_close = false;
			show_overlay = false;
		}

		if (!_ignore_shortcuts)
		{
			if (_input->is_key_pressed(_fps_key_data, _force_shortcut_modifiers))
				_show_fps = _show_fps ? 0 : 1;
			if (_input->is_key_pressed(_frametime_key_data, _force_shortcut_modifiers))
				_show_frametime = _show_frametime ? 0 : 1;
		}
	}

	if (_input_gamepad != nullptr)
	{
		if (_input_gamepad->is_button_down(input_gamepad::button_left_shoulder) &&
			_input_gamepad->is_button_down(input_gamepad::button_right_shoulder) &&
			_input_gamepad->is_button_pressed(input_gamepad::button_start))
		{
			show_overlay = !_show_overlay;
			show_overlay_source = api::input_source::gamepad;
		}
	}

#ifdef SHERBET_UI_HARNESS
	{
		std::error_code uih_ec;
		const std::filesystem::path uih_dir = _config_path.parent_path();
		if (s_uih.queue.empty() && s_uih.wait == 0 && !s_uih.busy && std::filesystem::exists(uih_dir / L"uih_cmd.txt", uih_ec))
		{
			{
				std::ifstream uih_file(uih_dir / L"uih_cmd.txt");
				for (std::string line; std::getline(uih_file, line);)
				{
					while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
						line.pop_back();
					if (!line.empty())
						s_uih.queue.push_back(line);
				}
			}
			std::filesystem::remove(uih_dir / L"uih_cmd.txt", uih_ec);
			s_uih.busy = true;
		}
		if (s_uih.wait > 0)
			s_uih.wait--;
		while (s_uih.wait == 0 && !s_uih.queue.empty())
		{
			const std::string line = s_uih.queue.front();
			s_uih.queue.erase(s_uih.queue.begin());
			const size_t sp = line.find(' ');
			const std::string cmd = line.substr(0, sp), arg = sp == std::string::npos ? std::string() : line.substr(sp + 1);
			if (cmd == "open") show_overlay = true;
			else if (cmd == "close") show_overlay = false;
			else if (cmd == "tab") _sherbet_tab = std::atoi(arg.c_str());
			else if (cmd == "mseg") _sherbet_market_seg = std::atoi(arg.c_str());
			else if (cmd == "sseg") _sherbet_settings_seg = std::atoi(arg.c_str());
			else if (cmd == "scroll") { s_uih.scroll = static_cast<float>(std::atof(arg.c_str())); s_uih.scroll_frames = 3; }
			else if (cmd == "mouse") { s_uih.mouse_on = arg != "off"; if (s_uih.mouse_on) std::sscanf(arg.c_str(), "%f %f", &s_uih.mouse_x, &s_uih.mouse_y); }
			else if (cmd == "down") s_uih.mouse_down = true;
			else if (cmd == "up") s_uih.mouse_down = false;
			else if (cmd == "wheel") s_uih.wheel = static_cast<float>(std::atof(arg.c_str()));
			else if (cmd == "theme") sherbet::set_active_theme(arg.c_str());
			else if (cmd == "wait") s_uih.wait = std::atoi(arg.c_str());
			else if (cmd == "trace") s_uih.trace = std::atoi(arg.c_str());
			else if (cmd == "wplace") { _sherbet_ime_whisper_placing = true; _sherbet_ime_whisper_intro = 0.0f; } // 귓속말 버튼 자리 잡기 화면
			// 커스텀 배경(GIF) 점검: 파일 바꾸기 / 새로고침 / 디바이스 리셋 흉내(runtime.cpp 의 해제 경로와 같은 줄) / 상태 기록
			else if (cmd == "bgfile") { _sherbet_bg_on = true; _sherbet_bg_file = arg; _sherbet_bg_dirty = true; }
			else if (cmd == "bgrefresh") { _sherbet_bg_dirty = true; _sherbet_bg_reload = true; }
			else if (cmd == "bgreset")
			{
				_device->destroy_resource(_sherbet_bg_tex);
				_sherbet_bg_tex = {};
				_device->destroy_resource_view(_sherbet_bg_srv);
				_sherbet_bg_srv = {};
				_sherbet_bg_dirty = true;
			}
			else if (cmd == "bgstat")
			{
				std::ofstream uih_bg(uih_dir / L"uih_bgstat.txt", std::ios::app);
				uih_bg << arg << " open=" << _show_overlay << " file=" << _sherbet_bg_file << " load=" << _sherbet_bg_load
					<< " srv=" << (_sherbet_bg_srv != 0) << " tex=" << _sherbet_bg_w << 'x' << _sherbet_bg_h;
				if (const std::shared_ptr<sherbet::bganim::shared> a = _sherbet_bg_anim)
				{
					std::lock_guard<std::mutex> lock(a->lock);
					size_t bytes = a->current.size();
					for (const sherbet::bganim::ready_frame &f : a->ring)
						bytes += f.px.size();
					uih_bg << " state=" << a->state.load() << " src=" << a->src_w << 'x' << a->src_h << " out=" << a->pl.out_w << 'x' << a->pl.out_h
						<< " too_big=" << a->pl.too_big << " frames=" << a->delays.size() << " ring=" << a->ring.size() << " bytes=" << bytes
						<< " decoded=" << a->decoded.load() << " dropped=" << a->dropped.load() << " loops=" << a->loops.load()
						<< " shown_seq=" << a->shown_seq << " uploads=" << a->uploads << " clock_ms=" << static_cast<long long>(a->clock_ms);
				}
				else
				{
					uih_bg << " anim=none";
				}
				uih_bg << '\n';
			}
			else if (cmd == "shot")
			{
				_screenshot_name = arg;
				_screenshot_save_gui = true;
				_should_save_screenshot = true; // 이 프레임 끝에 "<이름> Overlay.png" 로 저장된다
				s_uih.wait = 2;
			}
		}
		if (s_uih.busy && s_uih.queue.empty() && s_uih.wait == 0)
		{
			s_uih.busy = false;
			std::ofstream(uih_dir / L"uih_done.txt") << "done";
		}
	}
#endif

	if (show_overlay != _show_overlay)
	{
		// SHERBET: 메뉴에서 한글을 쳤어도 게임으로 돌아가면 영문으로(다음 키 누름 때 창 스레드에서 바꾼다).
		if (!show_overlay && _sherbet_ime_on && _input != nullptr && sherbet_feature_unlocked("imefix"))
			_input->sherbet_ime_request_english();
		if (!show_overlay)
		{
			// 사이드공지 창에서 한글로 바꿔 뒀으면 열기 전 상태로(키밀림 방지가 켜졌으면 위의 영문 요청이 한다)
			if ((_sherbet_side_quick || !_sherbet_side_fill_text.empty()) && _input != nullptr)
				_input->sherbet_ime_request_restore();
			// 큰 메뉴만 사라지는 연출을 한다. 작은 창(사이드공지)은 닫힌 직후에 채팅 키를 보내야 해서 바로 닫는다.
			s_sherbet_closing = (!_sherbet_side_quick && !_sherbet_mag_picking && !_sherbet_ime_whisper_placing) ? kSherbetCloseSec : 0.0f;
			_sherbet_side_quick = false; // 다음에 Home 으로 열면 늘 큰 메뉴
			_sherbet_side_fill_text.clear(); // 칸 채우던 중에 닫았으면 다음엔 검색부터
		}
		open_overlay(show_overlay, show_overlay_source);
	}
	// SHERBET: 입력기 요청(영문·한글·되돌리기)이 남아 있으면 게임 창 스레드가 바로 처리하게 신호를 보낸다.
	// 마우스·키를 기다리면 사이드공지 창을 닫고 바로 누른 T 가 한글 'ㅅ' 으로 채팅칸에 들어간다.
	if (_input != nullptr)
		_input->sherbet_ime_kick_if_pending();

	const bool show_splash_window = _show_splash && (is_loading() || (_reload_count <= 1 && (_last_present_time - _last_reload_time) < std::chrono::seconds(5)) || (!_show_overlay && _tutorial_index == 0 && _input != nullptr));

	// Do not show this message in the same frame the screenshot is taken (so that it won't show up on the GUI screenshot)
	const bool show_screenshot_message = (_show_screenshot_message || !_last_screenshot_save_successful) && !_should_save_screenshot && (_last_present_time - _last_screenshot_time) < std::chrono::seconds(_last_screenshot_save_successful ? 3 : 5);
	const bool show_preset_transition_message = _show_preset_transition_message && _is_in_preset_transition;
	const bool show_message_window = show_screenshot_message || show_preset_transition_message || !_preset_save_successful;

	const bool show_clock = _show_clock == 1 || (_show_overlay && _show_clock > 1);
	const bool show_fps = _show_fps == 1 || (_show_overlay && _show_fps > 1);
	const bool show_frametime = _show_frametime == 1 || (_show_overlay && _show_frametime > 1);
	const bool show_preset_name = _show_preset_name == 1 || (_show_overlay && _show_preset_name > 1);
	bool show_statistics_window = show_clock || show_fps || show_frametime || show_preset_name;
#if RESHADE_ADDON
	for (const addon_info &info : addon_loaded_info)
	{
		for (const addon_info::overlay_callback &widget : info.overlay_callbacks)
		{
			if (widget.title == "OSD")
			{
				show_statistics_window = true;
				break;
			}
		}
	}
#endif

	_ignore_shortcuts = false;
	_gather_gpu_statistics = false;
	_sherbet_engine_wanted = false; // SHERBET: 엔진룸 탭이 이 프레임에 그려지면 다시 true 가 된다
	_effects_expanded_state &= 2;

	// SHERBET: 「스프레이 트레이너가 지금 살아 있는가」 — 이 프레임 단 한 번의 판정.
	// 아래 early-out 조건과, 한참 밑의 기록기 게이트가 **둘 다** 이 값에서 나온다.
	// ⚠️ 여기를 다시 손으로 풀어 쓰지 말 것. early-out 조건과 기록기 게이트를 각각 적으면
	//    둘이 어긋나도 컴파일도 CI 도 전부 초록불인 채 기록만 조용히 0 이 된다(실제로 겪었다).
	//    잠금 판정이 여기 들어 있는 것도 같은 이유다 — 잠긴 기능은 화면뿐 아니라 **일도 멈춘다**.
	const bool sherbet_spray_unlocked = sherbet_feature_unlocked("spray");
	const bool sherbet_spray_on = sherbet::paid::spray_enabled(sherbet_spray_unlocked, _sherbet_spray_live, _sherbet_spray_chart);

	// SHERBET: 닫히는 연출의 시간은 여기서(early-out 위에서) 흐른다 — 그리는 쪽에 두면 창을 안 그리는 프레임엔 영영 안 끝난다.
	if (_show_overlay)
		s_sherbet_closing = 0.0f;
	else if (s_sherbet_closing > 0.0f)
		s_sherbet_closing = std::max(0.0f, s_sherbet_closing - _last_frame_duration.count() * 1e-9f);
	const bool sherbet_ghost = !_show_overlay && s_sherbet_closing > 0.0f; // 닫힌 뒤 사라지는 중인 큰 메뉴

	if (!show_splash_window && !show_message_window && !show_statistics_window && !_show_overlay && _preview_texture == std::numeric_limits<size_t>::max()
		&& !sherbet_ghost
		// SHERBET: 커스텀 조준점/반반 비교는 오버레이가 닫혀도 항상 그려야 하므로 early-out 하지 않는다.
		// (안 그러면 다른 GUI 요소가 없는 유저는 오버레이 닫을 때 조준점이 같이 사라진다)
		&& !_sherbet_crosshair_on && !_sherbet_val_on && !_sherbet_compare_active
		// SHERBET: 스프레이 기록도 오버레이가 닫힌 채로 돌아야 한다 — 실제로 총을 쏘는
		// 순간이 바로 그때다. 여기서 early-out 하면 기록 자체가 한 프레임도 돌지 않아
		// 「에임」 탭이 영영 0 을 보여준다.
		// 두 토글이 모두 꺼져 있으면(기본) 또는 기능이 잠겨 있으면 이 조건은 예전과 똑같이
		// 참이 되므로, 안 켠 구매자도 안 산 사람도 프레임 비용을 한 푼도 내지 않는다.
		&& !sherbet_spray_on
		// SHERBET(실험): 화면 이동 추정도 마찬가지다. 여기서 early-out 하면 프레임별 마우스
		// 이동 링이 한 번도 채워지지 않아, 리드백은 도는데 짝지을 마우스 값이 영영 0 이 된다
		// (= "화면은 움직이는데 마우스는 0" 이라는 완전히 틀린 그래프가 나온다).
		&& !_sherbet_motion_on
		// SHERBET: 일일 알림. **이 조건이 없으면 기능이 통째로 죽는다** — 알림이 떠야 하는
		// 밤 11시 50분은 정확히 오버레이가 닫혀 있는 시각이라, 여기서 early-out 하면
		// 판정 코드가 한 프레임도 돌지 않는다. CI 도 호스트 테스트도 전부 초록불인 채로
		// 아무 일도 안 일어난다(1.2.0 스프레이 트레이너에서 실제로 겪은 사고와 같은 함정).
		// 옵션이 꺼져 있으면(기본) 이 조건은 예전과 똑같이 참이 되어 프레임 비용이 0 이다.
		&& !_sherbet_alarm_on
		// SHERBET: 광고알리미도 같은 이유 — 울려야 하는 순간은 오버레이가 닫힌 게임 중이다.
		&& !_sherbet_ad_on
		// SHERBET: 자리비움 알리미도 같다 — 가만히 있은 시간은 오버레이가 닫힌 게임 중에 흐른다.
		&& !_sherbet_afk_on
		// SHERBET: 한글/영문 표시도 게임 중에 보이는 것이 목적이다(유료 — 잠겨 있으면 면제 안 함, 비용 0).
		&& !(_sherbet_ime_on && _sherbet_ime_show && sherbet_feature_unlocked("imefix"))
		// SHERBET: HUD 돋보기도 오버레이가 닫힌 채로 그려야 한다 — 게임하면서 보는 것이 목적이다.
		// ⚠️ **영역 잡는 중**도 반드시 면제한다. 잡을 땐 오버레이를 닫아야 HUD 가 보이는데,
		//    돋보기가 아직 꺼져 있는 상태(처음 잡는 경우)라 _sherbet_mag_on 만으로는 여기서
		//    early-out 되어 드래그가 한 프레임도 처리되지 않는다.
		&& !_sherbet_mag_on && !_sherbet_mag_picking
		// SHERBET: 렉카 쿨타임(압류 2분전 → 2분)도 기다리는 동안은 게임 중이다. 타이머가 없으면 비용 0.
		&& _sherbet_side_cool.empty()
#if RESHADE_ADDON
		&& !has_addon_event<addon_event::reshade_overlay>()
#endif
		)
	{
		if (_primary_input_handler && _input != nullptr)
		{
			_input->block_mouse_input(_block_input_next_frame);
			_input->block_keyboard_input(_block_input_next_frame);
			_input->block_mouse_cursor_warping(_block_input_next_frame);
		}
		return; // Early-out to avoid costly ImGui calls when no GUI elements are on the screen
	}

	build_font_atlas();

	ImGuiContext *const backup_context = ImGui::GetCurrentContext();
	ImGui::SetCurrentContext(_imgui_context);

	ImGuiIO &imgui_io = _imgui_context->IO;
	imgui_io.DeltaTime = _last_frame_duration.count() * 1e-9f;
	imgui_io.DisplaySize.x = static_cast<float>(_width);
	imgui_io.DisplaySize.y = static_cast<float>(_height);

	if (_input != nullptr)
	{
		imgui_io.MouseDrawCursor = _show_overlay && (!_should_save_screenshot || !_screenshot_save_gui);

		// Scale mouse position in case render resolution does not match the window size
		unsigned int max_position[2];
		_input->max_mouse_position(max_position);
		imgui_io.AddMousePosEvent(
			_input->mouse_position_x() * (imgui_io.DisplaySize.x / max_position[0]),
			_input->mouse_position_y() * (imgui_io.DisplaySize.y / max_position[1]));

		// Add wheel delta to the current absolute mouse wheel position
		imgui_io.AddMouseWheelEvent(0.0f, _input->mouse_wheel_delta());

		// Update all the button states
		constexpr std::pair<ImGuiKey, unsigned int> key_mappings[] = {
			{ ImGuiKey_Tab, input::key_tab },
			{ ImGuiKey_LeftArrow, input::key_left },
			{ ImGuiKey_RightArrow, input::key_right },
			{ ImGuiKey_UpArrow, input::key_up },
			{ ImGuiKey_DownArrow, input::key_down },
			{ ImGuiKey_PageUp, input::key_page_up },
			{ ImGuiKey_PageDown, input::key_page_down },
			{ ImGuiKey_End, input::key_end },
			{ ImGuiKey_Home, input::key_home },
			{ ImGuiKey_Insert, input::key_insert },
			{ ImGuiKey_Delete, input::key_delete },
			{ ImGuiKey_Backspace, input::key_backspace },
			{ ImGuiKey_Space, input::key_space },
			{ ImGuiKey_Enter, input::key_return },
			{ ImGuiKey_Escape, input::key_escape },
			{ ImGuiKey_LeftCtrl, input::key_left_ctrl },
			{ ImGuiKey_LeftShift, input::key_left_shift },
			{ ImGuiKey_LeftAlt, input::key_left_alt },
			{ ImGuiKey_LeftSuper, input::key_left_windows },
			{ ImGuiKey_RightCtrl, input::key_right_ctrl },
			{ ImGuiKey_RightShift, input::key_right_shift },
			{ ImGuiKey_RightAlt, input::key_right_alt },
			{ ImGuiKey_RightSuper, input::key_right_windows },
			{ ImGuiKey_Menu, input::key_application },
			{ ImGuiKey_0, '0' },
			{ ImGuiKey_1, '1' },
			{ ImGuiKey_2, '2' },
			{ ImGuiKey_3, '3' },
			{ ImGuiKey_4, '4' },
			{ ImGuiKey_5, '5' },
			{ ImGuiKey_6, '6' },
			{ ImGuiKey_7, '7' },
			{ ImGuiKey_8, '8' },
			{ ImGuiKey_9, '9' },
			{ ImGuiKey_A, 'A' },
			{ ImGuiKey_B, 'B' },
			{ ImGuiKey_C, 'C' },
			{ ImGuiKey_D, 'D' },
			{ ImGuiKey_E, 'E' },
			{ ImGuiKey_F, 'F' },
			{ ImGuiKey_G, 'G' },
			{ ImGuiKey_H, 'H' },
			{ ImGuiKey_I, 'I' },
			{ ImGuiKey_J, 'J' },
			{ ImGuiKey_K, 'K' },
			{ ImGuiKey_L, 'L' },
			{ ImGuiKey_M, 'M' },
			{ ImGuiKey_N, 'N' },
			{ ImGuiKey_O, 'O' },
			{ ImGuiKey_P, 'P' },
			{ ImGuiKey_Q, 'Q' },
			{ ImGuiKey_R, 'R' },
			{ ImGuiKey_S, 'S' },
			{ ImGuiKey_T, 'T' },
			{ ImGuiKey_U, 'U' },
			{ ImGuiKey_V, 'V' },
			{ ImGuiKey_W, 'W' },
			{ ImGuiKey_X, 'X' },
			{ ImGuiKey_Y, 'Y' },
			{ ImGuiKey_Z, 'Z' },
			{ ImGuiKey_F1, input::key_f1 },
			{ ImGuiKey_F2, input::key_f2 },
			{ ImGuiKey_F3, input::key_f3 },
			{ ImGuiKey_F4, input::key_f4 },
			{ ImGuiKey_F5, input::key_f5 },
			{ ImGuiKey_F6, input::key_f6 },
			{ ImGuiKey_F7, input::key_f7 },
			{ ImGuiKey_F8, input::key_f8 },
			{ ImGuiKey_F9, input::key_f9 },
			{ ImGuiKey_F10, input::key_f10 },
			{ ImGuiKey_F11, input::key_f11 },
			{ ImGuiKey_F12, input::key_f12 },
			{ ImGuiKey_Apostrophe, input::key_apostrophe },
			{ ImGuiKey_Comma, input::key_comma },
			{ ImGuiKey_Minus, input::key_minus },
			{ ImGuiKey_Period, input::key_period },
			{ ImGuiKey_Slash, input::key_slash },
			{ ImGuiKey_Semicolon, input::key_semicolon },
			{ ImGuiKey_Equal, input::key_plus },
			{ ImGuiKey_LeftBracket, input::key_left_bracket },
			{ ImGuiKey_Backslash, input::key_backslash },
			{ ImGuiKey_RightBracket, input::key_right_bracket },
			{ ImGuiKey_GraveAccent, input::key_grave_accent },
			{ ImGuiKey_CapsLock, input::key_caps_lock },
			{ ImGuiKey_ScrollLock, input::key_scroll_lock },
			{ ImGuiKey_NumLock, input::key_num_lock },
			{ ImGuiKey_PrintScreen, input::key_print_screen },
			{ ImGuiKey_Pause, input::key_pause },
			{ ImGuiKey_Keypad0, input::key_numpad_0 },
			{ ImGuiKey_Keypad1, input::key_numpad_1 },
			{ ImGuiKey_Keypad2, input::key_numpad_2 },
			{ ImGuiKey_Keypad3, input::key_numpad_3 },
			{ ImGuiKey_Keypad4, input::key_numpad_4 },
			{ ImGuiKey_Keypad5, input::key_numpad_5 },
			{ ImGuiKey_Keypad6, input::key_numpad_6 },
			{ ImGuiKey_Keypad7, input::key_numpad_7 },
			{ ImGuiKey_Keypad8, input::key_numpad_8 },
			{ ImGuiKey_Keypad9, input::key_numpad_9 },
			{ ImGuiKey_KeypadDecimal, input::key_numpad_decimal },
			{ ImGuiKey_KeypadDivide, input::key_numpad_divide },
			{ ImGuiKey_KeypadMultiply, input::key_numpad_multiply },
			{ ImGuiKey_KeypadSubtract, input::key_numpad_subtract },
			{ ImGuiKey_KeypadAdd, input::key_numpad_add },
			{ ImGuiMod_Ctrl, input::key_ctrl },
			{ ImGuiMod_Shift, input::key_shift },
			{ ImGuiMod_Alt, input::key_alt },
			{ ImGuiMod_Super, input::key_application },
		};

		// SHERBET: 글자를 **키보다 먼저** 넘긴다. 한글을 조합하다 Enter 를 누르면 입력기가 마지막 글자('렬')를
		// 확정한 직후 Enter 키가 같은 프레임에 들어온다. 키를 먼저 넘기면 입력칸이 Enter 를 먼저 처리해 끝나 버리고
		// 확정 글자는 갈 곳 없이 사라졌다(사이드공지 '141정렬' + Enter → '141정' 실측). 실제로도 글자가 먼저 왔다.
		for (ImWchar16 c : _input->text_input())
			imgui_io.AddInputCharacterUTF16(c);
		// SHERBET: 한 프레임 사이에 눌렀다 뗀 키도 눌림을 먼저 넘긴다. 지금 상태(떼어짐)만 넘기면 눌림이 통째로
		// 사라진다 — FPS 가 낮을 때 Enter 를 짧게 치면 사이드공지가 안 올라갔다(구매자 제보). ImGui 큐가
		// 눌림·뗌을 다음 프레임으로 나눠 처리하므로 입력칸은 Enter 를 한 번 본다.
		for (const std::pair<ImGuiKey, unsigned int> &mapping : key_mappings)
		{
			if (_input->sherbet_is_key_tapped(mapping.second))
				imgui_io.AddKeyEvent(mapping.first, true);
			imgui_io.AddKeyEvent(mapping.first, _input->is_key_down(mapping.second));
		}
#ifdef SHERBET_UI_HARNESS
		if (!s_uih.mouse_on) // 진짜 버튼 상태(늘 '뗌')와 명령으로 준 상태가 한 프레임에 섞이면 ImGui 가 눌렀다 뗐다로 읽는다
#endif
		for (ImGuiMouseButton i = 0; i < ImGuiMouseButton_COUNT; i++)
			imgui_io.AddMouseButtonEvent(i, _input->is_mouse_button_down(i));
		// SHERBET: 사라지는 중인 메뉴는 그림일 뿐이다 — 게임으로 돌아간 마우스·키에 반응하면 안 된다.
		if (sherbet_ghost)
		{
			imgui_io.ClearEventsQueue();
			imgui_io.ClearInputKeys();
			imgui_io.ClearInputMouse();
		}
#ifdef SHERBET_UI_HARNESS
		// 진짜 마우스 대신 명령으로 준 위치·버튼·휠을 쓴다(뒤에 넣은 이벤트가 이긴다)
		if (s_uih.mouse_on)
		{
			imgui_io.AddMousePosEvent(s_uih.mouse_x, s_uih.mouse_y);
			imgui_io.AddMouseButtonEvent(0, s_uih.mouse_down);
			if (s_uih.wheel != 0.0f)
			{
				imgui_io.AddMouseWheelEvent(0.0f, s_uih.wheel);
				s_uih.wheel = 0.0f;
			}
		}
#endif
	}

	if (_input_gamepad != nullptr)
	{
		if (_input_gamepad->is_connected())
		{
			imgui_io.BackendFlags |= ImGuiBackendFlags_HasGamepad;

			constexpr std::pair<ImGuiKey, input_gamepad::button> button_mappings[] = {
				{ ImGuiKey_GamepadStart, input_gamepad::button_start },
				{ ImGuiKey_GamepadBack, input_gamepad::button_back },
				{ ImGuiKey_GamepadFaceLeft, input_gamepad::button_x },
				{ ImGuiKey_GamepadFaceRight, input_gamepad::button_b },
				{ ImGuiKey_GamepadFaceUp, input_gamepad::button_y },
				{ ImGuiKey_GamepadFaceDown, input_gamepad::button_a },
				{ ImGuiKey_GamepadDpadLeft, input_gamepad::button_dpad_left },
				{ ImGuiKey_GamepadDpadRight, input_gamepad::button_dpad_right },
				{ ImGuiKey_GamepadDpadUp, input_gamepad::button_dpad_up },
				{ ImGuiKey_GamepadDpadDown, input_gamepad::button_dpad_down },
				{ ImGuiKey_GamepadL1, input_gamepad::button_left_shoulder },
				{ ImGuiKey_GamepadR1, input_gamepad::button_right_shoulder },
				{ ImGuiKey_GamepadL3, input_gamepad::button_left_thumb },
				{ ImGuiKey_GamepadR3, input_gamepad::button_right_thumb },
			};

			for (const std::pair<ImGuiKey, input_gamepad::button> &mapping : button_mappings)
				imgui_io.AddKeyEvent(mapping.first, _input_gamepad->is_button_down(mapping.second));

			imgui_io.AddKeyAnalogEvent(ImGuiKey_GamepadL2, _input_gamepad->left_trigger_position() != 0.0f, _input_gamepad->left_trigger_position());
			imgui_io.AddKeyAnalogEvent(ImGuiKey_GamepadR2, _input_gamepad->right_trigger_position() != 0.0f, _input_gamepad->right_trigger_position());
			imgui_io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickLeft, _input_gamepad->left_thumb_axis_x() < 0.0f, -std::min(_input_gamepad->left_thumb_axis_x(), 0.0f));
			imgui_io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickRight, _input_gamepad->left_thumb_axis_x() > 0.0f, std::max(_input_gamepad->left_thumb_axis_x(), 0.0f));
			imgui_io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickUp, _input_gamepad->left_thumb_axis_y() > 0.0f, std::max(_input_gamepad->left_thumb_axis_y(), 0.0f));
			imgui_io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, _input_gamepad->left_thumb_axis_y() < 0.0f, -std::min(_input_gamepad->left_thumb_axis_y(), 0.0f));
		}
		else
		{
			imgui_io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
		}
	}

	ImGui::NewFrame();

	// SHERBET: 반반 비교 슬라이더. on_present() 에서 떠 둔 '효과 적용 전' 스냅샷의 왼쪽 split
	// 영역을 게임 위(오버레이 아래)에 겹쳐 그리고, 가운데에 드래그 가능한 분할선을 표시한다.
	// 비교가 꺼져 있으면(기본) 전부 스킵되어 렌더에 영향 없음.
	if (_sherbet_compare_active && _sherbet_before_srv != 0 && !is_loading() && !_techniques.empty())
	{
		const ImGuiViewport *const cmp_vp = ImGui::GetMainViewport();
		const ImVec2 p0 = cmp_vp->Pos, sz = cmp_vp->Size;
		const float split = ImClamp(_sherbet_compare_split, 0.02f, 0.98f);
		const float split_x = p0.x + sz.x * split;

		ImDrawList *const dl = ImGui::GetBackgroundDrawList();
		dl->AddImage(_sherbet_before_srv.handle, p0, ImVec2(split_x, p0.y + sz.y), ImVec2(0, 0), ImVec2(split, 1));
		dl->AddLine(ImVec2(split_x, p0.y), ImVec2(split_x, p0.y + sz.y), IM_COL32(255, 255, 255, 235), 2.0f);
		const ImVec2 handle(split_x, p0.y + sz.y * 0.5f);
		dl->AddCircleFilled(handle, 13.0f, IM_COL32(255, 255, 255, 240));
		dl->AddCircle(handle, 13.0f, IM_COL32(0, 0, 0, 90), 0, 2.0f);
		dl->AddText(ImVec2(p0.x + 14, p0.y + 12), IM_COL32(255, 255, 255, 220), "BEFORE");
		const char *const cmp_after = "AFTER";
		dl->AddText(ImVec2(p0.x + sz.x - ImGui::CalcTextSize(cmp_after).x - 14, p0.y + 12), IM_COL32(255, 255, 255, 220), cmp_after);

		// 드래그 — 오버레이가 열려 있을 때만. 분할선 근처를 누르면 잡고, 마우스를 따라 이동.
		if (_input != nullptr && show_overlay)
		{
			const ImVec2 m = _imgui_context->IO.MousePos;
			const bool near_line = (m.x > split_x ? m.x - split_x : split_x - m.x) < 26.0f;
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && near_line && !_imgui_context->IO.WantCaptureMouse)
				_sherbet_compare_dragging = true;
			if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
				_sherbet_compare_dragging = false;
			if (_sherbet_compare_dragging && sz.x > 1.0f)
				_sherbet_compare_split = ImClamp((m.x - p0.x) / sz.x, 0.0f, 1.0f);
		}
	}

	// SHERBET: 스프레이 트레이너 입력 샘플링. **오버레이 게이트 바깥**이라 오버레이를 열지
	// 않아도 매 프레임 돈다 — 실제로 총을 쏘는 순간은 오버레이가 닫혀 있을 때다.
	// ⚠️ raw_mouse_delta_x/y() 는 **읽으면 리셋**이다. 프레임당 정확히 한 번, 여기서만 읽는다.
	//    진단 표시도 기록도 이 한 번의 값을 나눠 쓴다(두 곳에서 읽으면 각자 절반만 본다).
	if (_input != nullptr)
	{
		const int raw_dx = _input->raw_mouse_delta_x();
		const int raw_dy = _input->raw_mouse_delta_y();
		const bool lmb = _input->is_mouse_button_down(0);
		const bool fire = lmb && !_sherbet_spray_lmb_prev; // 상승 엣지
		// 직전 상태는 오버레이 상태와 무관하게 갱신한다 — 오버레이에서 누른 채로 닫으면
		// 다음 프레임에 가짜 엣지가 잡힌다.
		_sherbet_spray_lmb_prev = lmb;

		// SHERBET(실험): 화면 이동 추정용 마우스 이동 링. 화면 쪽 추정치는 리드백 지연 때문에
		// **두 프레임 늦게** 나오므로, 그때 짝지을 수 있도록 프레임별로 남겨 둔다.
		// ⚠️ 위에서 이미 읽어 리셋한 값을 나눠 쓴다(raw_mouse_delta_x/y 를 여기서 또 읽으면
		//    스프레이 기록과 서로 절반씩만 보게 된다).
		// ⚠️ 카운터는 **오버레이가 열려 있어도** 증가한다 — runtime.cpp 의 추정 쪽이
		//    "슬롯이 몇 프레임 묵었나"로 유효성을 판단하므로 프레임 축이 멈추면 안 된다.
		if (_sherbet_motion_on)
		{
			const int mi = static_cast<int>(_sherbet_motion_frame % kSherbetMotionMouseRing);
			_sherbet_motion_mouse[mi][0] = static_cast<float>(raw_dx);
			_sherbet_motion_mouse[mi][1] = static_cast<float>(raw_dy);
			_sherbet_motion_frame++;
		}

		// 두 토글이 모두 꺼져 있으면(기본) 아무것도 기록하지 않는다. 기능이 잠겨 있어도 마찬가지다 —
		// 안 산 사람의 기록을 몰래 쌓아두지 않는다(잠긴 기능은 화면뿐 아니라 **일도 멈춘다**).
		// 오버레이가 열려 있는 동안도 기록하지 않는다(스펙 §5.3) — UI 를 조작하는 클릭·이동은
		// 사격이 아니다. 위에서 이미 읽어 리셋했으므로 그 이동이 다음 구간으로 새지도 않는다.
		// ⚠️ 위 early-out 조건(sherbet_spray_on)과 **같은 술어 집합**에서 나온다. 여기를
		//    손으로 풀어 쓰면 둘이 어긋나 "그릴 게 없어 return 했는데 기록은 돌아야 한다"가 된다.
		if (sherbet::paid::spray_recording(sherbet_spray_unlocked, _sherbet_spray_live, _sherbet_spray_chart, _show_overlay))
		{
			if (fire)
			{
				_sherbet_spray_clicks++;
				_sherbet_spray_fade = 2.0f; // 마지막 발사 기준 2초 페이드아웃 재장전
			}
			// 부호 있는 합은 좌우로 흔들면 상쇄돼 0 근처에 머문다 — 진단용으로는
			// "흔들면 확실히 올라가는" 절대값 합이 맞다. INT32_MIN 방어로 long long 경유.
			const long long adx = raw_dx < 0 ? -static_cast<long long>(raw_dx) : raw_dx;
			const long long ady = raw_dy < 0 ? -static_cast<long long>(raw_dy) : raw_dy;
			_sherbet_spray_move_total += static_cast<unsigned long long>(adx + ady);

			// 슬라이더 값이 바뀌었을 수 있으므로 매 프레임 반영한다(정수 비교 두 번).
			_sherbet_spray.set_gap_ms(_sherbet_spray_gap_ms);
			_sherbet_spray.on_frame(imgui_io.DeltaTime, raw_dx, raw_dy, fire);
		}

		// SHERBET: 에임 트레이너도 **같은 한 번 읽은 델타**를 쓴다. 여기서 또 읽으면
		// 스프레이와 서로 절반씩만 보게 된다(raw_mouse_delta 는 읽으면 리셋이다).
		sherbet_aim_frame(imgui_io.DeltaTime, raw_dx, raw_dy, fire);

		if (_sherbet_spray_fade > 0.0f)
			_sherbet_spray_fade = ImMax(0.0f, _sherbet_spray_fade - imgui_io.DeltaTime);
	}

	// 위쪽 알림 상자(일일 알림·광고알리미)의 아래 끝. 자리비움 경고가 그 밑에 놓인다.
	float sherbet_alarm_bottom = 0.0f;

	// SHERBET: 일일 알림 — 정한 시각이 되면 몇 초만 떴다 사라진다. 상시 표시가 아니다.
	// (평소에는 remaining 이 0 이라 아무것도 그리지 않는다.)
	// 시각 조회는 1초에 한 번이면 충분하다(분 단위 판정). 매 프레임 localtime 을 부르지 않는다.
	if (_sherbet_alarm_on && sherbet::alarm::due_for_check(_sherbet_alarm, imgui_io.DeltaTime))
	{
		const std::time_t alarm_now = std::time(nullptr);
		struct tm alarm_tm; localtime_s(&alarm_tm, &alarm_now);
		if (sherbet::alarm::should_fire(_sherbet_alarm,
				sherbet::alarm::minute_of_day(alarm_tm.tm_hour, alarm_tm.tm_min),
				sherbet::alarm::minute_of_day(_sherbet_alarm_hour, _sherbet_alarm_min), true))
			_sherbet_alarm.remaining = ImMax(1.0f, _sherbet_alarm_secs); // 여기서만 켜진다
	}
	// 남은 시간이 있을 때만 그린다. 설정 탭의 「테스트」 버튼도 remaining 을 올려 같은 길로 온다.
	if (sherbet::alarm::tick_visible(_sherbet_alarm, imgui_io.DeltaTime))
	{
		static const char *const kAlarmDefault =
			"\xEC\x9D\xBC\xEC\x9D\xBC\xEB\xB3\xB4\xEC\x83\x81\xEC\x9D\x84 \xEB\xB0\x9B\xEC\x95\x84\xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94!"; // "일일보상을 받아주세요!"
		const char *const al_text = _sherbet_alarm_text.empty() ? kAlarmDefault : _sherbet_alarm_text.c_str();
		const float al_a = sherbet::alarm::fade_alpha(_sherbet_alarm);
		const sherbet::theme &al_t = sherbet::active_theme();
		const ImGuiViewport *const al_vp = ImGui::GetMainViewport();
		ImDrawList *const al = ImGui::GetForegroundDrawList();
		const float al_sz = _imgui_context->Style.FontSizeBase * 1.5f;
		const ImVec2 al_ts = _sherbet_title_font->CalcTextSizeA(al_sz, FLT_MAX, 0.0f, al_text);
		// 화면 위쪽 가운데 — 조준점(중앙)·OSD(모서리)와 안 겹치는 자리.
		const ImVec2 al_p(al_vp->Pos.x + (al_vp->Size.x - al_ts.x) * 0.5f, al_vp->Pos.y + al_vp->Size.y * 0.12f);
		const float al_pad = 18.0f;
		al->AddRectFilled(ImVec2(al_p.x - al_pad, al_p.y - al_pad * 0.5f),
			ImVec2(al_p.x + al_ts.x + al_pad, al_p.y + al_ts.y + al_pad * 0.5f),
			sherbet::with_alpha(al_t.panel, static_cast<int>(220 * al_a)), 14.0f);
		al->AddText(_sherbet_title_font, al_sz, al_p,
			sherbet::with_alpha(al_t.text, static_cast<int>(255 * al_a)), al_text);
		sherbet_alarm_bottom = al_p.y + al_ts.y + al_pad * 0.5f;
	}

	// SHERBET: 광고알리미 — 정한 간격마다 몇 초 떴다 사라진다. 일일 알림과 같은 모양·자리.
	// 판정은 double 비교 한 번이라 매 프레임 돌려도 된다(시각 변환 없음, 단조 시계).
	if (sherbet::adalarm::should_fire(_sherbet_ad,
			std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),
			_sherbet_ad_interval, _sherbet_ad_on))
		_sherbet_ad.show.remaining = ImMax(1.0f, _sherbet_ad_secs); // 여기서만 켜진다(테스트 버튼 제외)
	if (sherbet::alarm::tick_visible(_sherbet_ad.show, imgui_io.DeltaTime))
	{
		static const char *const kAdDefault =
			"\xEA\xB4\x91\xEA\xB3\xA0 \xEC\xB1\x84\xED\x8C\x85\xEC\x9D\x84 \xEC\x98\xAC\xEB\xA0\xA4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94!"; // "광고 채팅을 올려 주세요!"
		const std::string ad_text = std::string(ICON_FK_BULLHORN "  ") +
			(_sherbet_ad_text.empty() ? kAdDefault : _sherbet_ad_text.c_str());
		const float ad_a = sherbet::alarm::fade_alpha(_sherbet_ad.show);
		const sherbet::theme &ad_t = sherbet::active_theme();
		const ImGuiViewport *const ad_vp = ImGui::GetMainViewport();
		ImDrawList *const ad = ImGui::GetForegroundDrawList();
		// 일일 알림(×1.5)의 4배. 게임 중에 한눈에 보여야 한다(사용자 요청).
		// 상수 배율이라 동적 아틀라스가 매 프레임 다시 굽지 않는다.
		const float ad_sz = _imgui_context->Style.FontSizeBase * 6.0f;
		// 광고 문구는 길 수 있다 — 화면 폭의 70% 에서 줄을 바꾼다.
		const float ad_wrap = ad_vp->Size.x * 0.7f;
		const ImVec2 ad_ts = _sherbet_title_font->CalcTextSizeA(ad_sz, FLT_MAX, ad_wrap, ad_text.c_str());
		const float ad_pad = ad_sz * 0.5f;
		// 일일 알림과 같은 자리. 둘이 동시에 떠 있으면 그 상자 아래로 내려 겹치지 않게 한다
		// (일일 알림 상자 높이 = 그쪽 글자 한 줄 + 위아래 여백 18).
		float ad_y = ad_vp->Pos.y + ad_vp->Size.y * 0.12f;
		if (_sherbet_alarm.remaining > 0.0f)
			ad_y += _imgui_context->Style.FontSizeBase * 1.5f * 1.3f + 18.0f + 12.0f + ad_pad * 0.5f;
		const ImVec2 ad_p(ad_vp->Pos.x + (ad_vp->Size.x - ad_ts.x) * 0.5f, ad_y);
		ad->AddRectFilled(ImVec2(ad_p.x - ad_pad, ad_p.y - ad_pad * 0.5f),
			ImVec2(ad_p.x + ad_ts.x + ad_pad, ad_p.y + ad_ts.y + ad_pad * 0.5f),
			sherbet::with_alpha(ad_t.panel, static_cast<int>(220 * ad_a)), ad_sz * 0.4f);
		ad->AddText(_sherbet_title_font, ad_sz, ad_p,
			sherbet::with_alpha(ad_t.text, static_cast<int>(255 * ad_a)), ad_text.c_str(), nullptr, ad_wrap);
		sherbet_alarm_bottom = ad_p.y + ad_ts.y + ad_pad * 0.5f;
	}

	// SHERBET: 자리비움 알리미 — 이동 키(W·A·S·D)를 안 누른 채 정한 시간이 지나면 뜨고, **움직일 때까지** 떠 있다.
	// 리쉐이드가 키보드를 막고 있는 동안(메뉴 입력칸에 글을 치는 중) 누른 키는 게임에 안 가므로 세지 않는다.
	// 판정은 double 비교 몇 번이라 매 프레임 돌려도 된다. 꺼져 있으면 세던 것을 지우고 끝난다.
	sherbet::afk::update(_sherbet_afk,
		std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),
		_sherbet_afk_minutes, _sherbet_afk_on,
		_input != nullptr && !_input->is_blocking_keyboard_input() &&
		(_input->is_key_down('W') || _input->is_key_down('A') || _input->is_key_down('S') || _input->is_key_down('D')));
	if (sherbet::alarm::tick_visible(_sherbet_afk.show, imgui_io.DeltaTime))
	{
		static const char *const kAfkText = ICON_FK_HOURGLASS_HALF "  "
			"\xEC\x9E\x90\xEB\xA6\xAC\xEB\xB9\x84\xEC\x9B\x80 \xEA\xB2\xBD\xEA\xB3\xA0! \xEC\x9B\x80\xEC\xA7\x81\xEC\x97\xAC \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"; // "자리비움 경고! 움직여 주세요"
		const float afk_a = sherbet::alarm::fade_alpha(_sherbet_afk.show);
		const sherbet::theme &afk_t = sherbet::active_theme();
		const ImGuiViewport *const afk_vp = ImGui::GetMainViewport();
		ImDrawList *const afk = ImGui::GetForegroundDrawList();
		// 광고알리미와 같은 크기 — 딴 데를 보다가도 눈에 들어와야 한다. 상수 배율이라 매 프레임 다시 굽지 않는다.
		const float afk_sz = _imgui_context->Style.FontSizeBase * 6.0f;
		const float afk_wrap = afk_vp->Size.x * 0.7f;
		const ImVec2 afk_ts = _sherbet_title_font->CalcTextSizeA(afk_sz, FLT_MAX, afk_wrap, kAfkText);
		const float afk_pad = afk_sz * 0.5f;
		// 일일 알림·광고알리미와 같은 자리. 그쪽이 떠 있으면 그 상자 아래로 내려 겹치지 않게 한다.
		const ImVec2 afk_p(afk_vp->Pos.x + (afk_vp->Size.x - afk_ts.x) * 0.5f,
			ImMax(afk_vp->Pos.y + afk_vp->Size.y * 0.12f, sherbet_alarm_bottom + 12.0f + afk_pad * 0.5f));
		afk->AddRectFilled(ImVec2(afk_p.x - afk_pad, afk_p.y - afk_pad * 0.5f),
			ImVec2(afk_p.x + afk_ts.x + afk_pad, afk_p.y + afk_ts.y + afk_pad * 0.5f),
			sherbet::with_alpha(afk_t.panel, static_cast<int>(220 * afk_a)), afk_sz * 0.4f);
		afk->AddText(_sherbet_title_font, afk_sz, afk_p,
			sherbet::with_alpha(afk_t.text, static_cast<int>(255 * afk_a)), kAfkText, nullptr, afk_wrap);
	}

	// SHERBET: 남은 시간 표시 — 자리비움 경고·다음 광고 알림까지 남은 시간을 작은 알약으로 계속 보여 준다.
	// 메뉴의 카드 머리줄에만 있던 숫자를 게임 중에도 보이게 한 것이다(사용자 요청). 켜진 것만 한 줄에 나란히 놓는다.
	{
		const double tm_now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		const int tm_left[2] = {
			_sherbet_afk_on && _sherbet_afk_show ? sherbet::afk::seconds_left(_sherbet_afk, tm_now, _sherbet_afk_minutes) : -1,
			_sherbet_ad_on && _sherbet_ad_show ? sherbet::adalarm::seconds_left(_sherbet_ad, tm_now) : -1 };
		if (tm_left[0] >= 0 || tm_left[1] >= 0)
		{
			static const char *const kTmIcon[2] = { ICON_FK_HOURGLASS_HALF, ICON_FK_BULLHORN };
			const sherbet::theme &tm_t = sherbet::active_theme();
			const ImGuiViewport *const tm_vp = ImGui::GetMainViewport();
			ImFont *const tm_font = ImGui::GetFont();
			const float tm_sz = _imgui_context->Style.FontSizeBase * 1.5f; // 상수 배율 — 동적 아틀라스 재굽기 방지
			const float tm_gap = tm_sz * 0.9f, tm_px = tm_sz * 0.7f, tm_py = tm_sz * 0.3f;
			// 칸 폭은 숫자를 전부 0 으로 놓고 잰다 — 1초마다 글자 폭이 달라져 알약이 출렁이지 않게.
			char tm_text[2][32] = {};
			float tm_seg[2] = {}, tm_w = tm_px * 2.0f, tm_th = 0.0f;
			for (int i = 0; i < 2; ++i)
			{
				if (tm_left[i] < 0)
					continue;
				char tm_meas[32];
				std::snprintf(tm_text[i], sizeof(tm_text[i]), "%s %d:%02d", kTmIcon[i], tm_left[i] / 60, tm_left[i] % 60);
				std::snprintf(tm_meas, sizeof(tm_meas), "%s %s:00", kTmIcon[i], tm_left[i] >= 6000 ? "000" : tm_left[i] >= 600 ? "00" : "0");
				const ImVec2 tm_ts = tm_font->CalcTextSizeA(tm_sz, FLT_MAX, 0.0f, tm_meas);
				tm_seg[i] = tm_ts.x;
				tm_th = ImMax(tm_th, tm_ts.y);
				tm_w += tm_ts.x;
			}
			if (tm_left[0] >= 0 && tm_left[1] >= 0)
				tm_w += tm_gap;
			const float tm_h = tm_th + tm_py * 2.0f;

			// 위치 — 한글/영문 표시와 같은 규칙: 화면 비율로 저장하고, **끌고 있을 때만** 창에서 읽어 저장한다.
			ImGuiWindow *const tm_win = ImGui::FindWindowByName("##sherbet_timers");
			const bool tm_drag = _show_overlay && tm_win != nullptr && _imgui_context->MovingWindow == tm_win;
			const float tm_room_x = ImMax(0.0f, tm_vp->Size.x - tm_w), tm_room_y = ImMax(0.0f, tm_vp->Size.y - tm_h);
			if (!tm_drag)
				ImGui::SetNextWindowPos(ImVec2(tm_vp->Pos.x + _sherbet_timer_pos[0] * tm_room_x, tm_vp->Pos.y + _sherbet_timer_pos[1] * tm_room_y));
			ImGui::SetNextWindowSize(ImVec2(tm_w, tm_h));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
			ImGuiWindowFlags tm_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings |
				ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBackground;
			if (!_show_overlay)
				tm_flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
			ImGui::Begin("##sherbet_timers", nullptr, tm_flags);
			{
				ImDrawList *const tm_dl = ImGui::GetWindowDrawList();
				const ImVec2 tm_p0 = ImGui::GetWindowPos();
				// 게임 중엔 조용히, 메뉴가 열려 있으면(옮기는 중) 또렷하게.
				const float tm_a = _show_overlay ? 1.0f : 0.75f;
				tm_dl->AddRectFilled(tm_p0, ImVec2(tm_p0.x + tm_w, tm_p0.y + tm_h),
					sherbet::with_alpha(tm_t.panel, static_cast<ImU32>(175 * tm_a)), tm_h * 0.5f);
				if (_show_overlay)
					tm_dl->AddRect(tm_p0, ImVec2(tm_p0.x + tm_w, tm_p0.y + tm_h),
						sherbet::with_alpha(tm_t.border, static_cast<ImU32>(150 * tm_a)), tm_h * 0.5f, 0, 1.5f);
				float tm_x = tm_p0.x + tm_px;
				for (int i = 0; i < 2; ++i)
				{
					if (tm_left[i] < 0)
						continue;
					tm_dl->AddText(tm_font, tm_sz, ImVec2(tm_x, tm_p0.y + tm_py),
						sherbet::with_alpha(tm_t.text, static_cast<ImU32>(240 * tm_a)), tm_text[i]);
					tm_x += tm_seg[i] + tm_gap;
				}
				ImGui::Dummy(ImVec2(tm_w, tm_h));
				if (_show_overlay && ImGui::IsWindowHovered())
					ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);

				if (tm_drag)
				{
					const ImVec2 wp = ImGui::GetWindowPos();
					const float nx = ImClamp(tm_room_x > 1.0f ? (wp.x - tm_vp->Pos.x) / tm_room_x : 0.5f, 0.0f, 1.0f);
					const float ny = ImClamp(tm_room_y > 1.0f ? (wp.y - tm_vp->Pos.y) / tm_room_y : 0.0f, 0.0f, 1.0f);
					if (fabsf(nx - _sherbet_timer_pos[0]) > 0.001f || fabsf(ny - _sherbet_timer_pos[1]) > 0.001f)
					{
						_sherbet_timer_pos[0] = nx;
						_sherbet_timer_pos[1] = ny;
						save_config();
					}
				}
			}
			ImGui::End();
			ImGui::PopStyleVar(3);
		}
	}

	// SHERBET: 한글/영문 표시 — 화면 위쪽 가운데에 작은 알약 하나. 화면을 가리지 않게 평소엔 흐리고,
	// 바뀐 직후 1초 남짓 또렷했다가 가라앉는다. 한글(무빙이 밀릴 수 있는 상태)은 강조색 점, 영문은 흐린 점.
	// 입력기 상태는 input 이 키를 뗄 때마다 창 스레드에서 읽어 둔 값이다(-1 = 아직 모름/입력기 없는 창 → 안 그린다).
	if (_sherbet_ime_on && _sherbet_ime_show && _input != nullptr && sherbet_feature_unlocked("imefix"))
	{
		const int ime_mode = _input->sherbet_ime_mode();
		// 귓속말 중엔 '한글' 대신 '귓속말' — 따로 세어 한글→귓속말로 바뀔 때도 잠깐 또렷해진다.
		const bool ime_whisper = ime_mode == 1 && _input->sherbet_ime_whisper_active();
		const int ime_shown = ime_whisper ? 2 : ime_mode;
		if (ime_shown != _sherbet_ime_last_mode)
		{
			_sherbet_ime_last_mode = ime_shown;
			_sherbet_ime_flash = 1.0f;
		}
		_sherbet_ime_flash = ImMax(0.0f, _sherbet_ime_flash - imgui_io.DeltaTime / 1.2f);
		// 메뉴가 열려 있으면 상태를 아직 몰라도 그린다 — 끌어서 옮길 대상이 보여야 한다.
		if (ime_mode >= 0 || _show_overlay)
		{
			const sherbet::theme &im_t = sherbet::active_theme();
			const ImGuiViewport *const im_vp = ImGui::GetMainViewport();
			ImFont *const im_font = ImGui::GetFont();
			const float im_sz = _imgui_context->Style.FontSizeBase * 0.95f; // 상수 배율 — 동적 아틀라스 재굽기 방지
			static const char *const kImeKo = "\xED\x95\x9C\xEA\xB8\x80"; // "한글"
			static const char *const kImeEn = "\xEC\x98\x81\xEB\xAC\xB8"; // "영문"
			static const char *const kImeWh = "\xEA\xB7\x93\xEC\x86\x8D\xEB\xA7\x90"; // "귓속말"
			const bool im_ko = ime_mode == 1;
			const char *const im_label = ime_whisper ? kImeWh : im_ko ? kImeKo : kImeEn;
			// 폭은 두 글자 중 넓은 쪽으로 고정 — 바뀔 때 크기가 달라지면 비율 위치가 출렁인다.
			// 귓속말 옵션을 켠 사람만 세 글자 폭으로 잡는다(안 쓰는 사람의 표시는 그대로).
			float im_tw = ImMax(im_font->CalcTextSizeA(im_sz, FLT_MAX, 0.0f, kImeKo).x, im_font->CalcTextSizeA(im_sz, FLT_MAX, 0.0f, kImeEn).x);
			if (_sherbet_ime_whisper_on)
				im_tw = ImMax(im_tw, im_font->CalcTextSizeA(im_sz, FLT_MAX, 0.0f, kImeWh).x);
			const float im_th = im_font->CalcTextSizeA(im_sz, FLT_MAX, 0.0f, im_label).y;
			const float im_r = im_sz * 0.2f, im_gap = im_sz * 0.45f, im_px = im_sz * 0.7f, im_py = im_sz * 0.3f;
			const float im_w = im_px + im_r * 2.0f + im_gap + im_tw + im_px;
			const float im_h = im_th + im_py * 2.0f;

			// 위치 — FPS 표시와 같은 규칙: 화면 비율로 저장하고, **끌고 있을 때만** 창에서 읽어 저장한다
			// (여닫기만으로 위치가 기어가던 OSD 버그를 처음부터 피한다).
			ImGuiWindow *const im_win = ImGui::FindWindowByName("##sherbet_ime");
			const bool im_drag = _show_overlay && im_win != nullptr && _imgui_context->MovingWindow == im_win;
			const float im_room_x = ImMax(0.0f, im_vp->Size.x - im_w), im_room_y = ImMax(0.0f, im_vp->Size.y - im_h);
			if (!im_drag)
				ImGui::SetNextWindowPos(ImVec2(im_vp->Pos.x + _sherbet_ime_pos[0] * im_room_x, im_vp->Pos.y + _sherbet_ime_pos[1] * im_room_y));
			ImGui::SetNextWindowSize(ImVec2(im_w, im_h));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
			ImGuiWindowFlags im_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings |
				ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBackground;
			if (!_show_overlay)
				im_flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
			ImGui::Begin("##sherbet_ime", nullptr, im_flags);
			{
				ImDrawList *const im_dl = ImGui::GetWindowDrawList();
				const ImVec2 im_p0 = ImGui::GetWindowPos();
				// 평소 투명도: 영문은 조용히, 한글은 조금 더 보이게. 바뀐 직후·메뉴 열림(옮기는 중)엔 또렷하게.
				const float im_base = im_ko ? 0.85f : 0.55f;
				const float im_a = _show_overlay ? 1.0f : im_base + (1.0f - im_base) * _sherbet_ime_flash;
				im_dl->AddRectFilled(im_p0, ImVec2(im_p0.x + im_w, im_p0.y + im_h),
					sherbet::with_alpha(im_t.panel, static_cast<ImU32>(175 * im_a)), im_h * 0.5f);
				if (im_ko || _show_overlay)
					im_dl->AddRect(im_p0, ImVec2(im_p0.x + im_w, im_p0.y + im_h),
						sherbet::with_alpha(im_ko ? im_t.accent : im_t.border, static_cast<ImU32>(150 * im_a)), im_h * 0.5f, 0, 1.5f);
				im_dl->AddCircleFilled(ImVec2(im_p0.x + im_px + im_r, im_p0.y + im_h * 0.5f), im_r,
					sherbet::with_alpha(im_ko ? im_t.accent : im_t.text_dim, static_cast<ImU32>(255 * im_a)));
				im_dl->AddText(im_font, im_sz, ImVec2(im_p0.x + im_px + im_r * 2.0f + im_gap, im_p0.y + im_py),
					sherbet::with_alpha(im_t.text, static_cast<ImU32>(240 * im_a)), im_label);
				ImGui::Dummy(ImVec2(im_w, im_h));
				if (_show_overlay && ImGui::IsWindowHovered())
					ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);

				if (im_drag)
				{
					const ImVec2 wp = ImGui::GetWindowPos();
					const float nx = ImClamp(im_room_x > 1.0f ? (wp.x - im_vp->Pos.x) / im_room_x : 0.5f, 0.0f, 1.0f);
					const float ny = ImClamp(im_room_y > 1.0f ? (wp.y - im_vp->Pos.y) / im_room_y : 0.0f, 0.0f, 1.0f);
					if (fabsf(nx - _sherbet_ime_pos[0]) > 0.001f || fabsf(ny - _sherbet_ime_pos[1]) > 0.001f)
					{
						_sherbet_ime_pos[0] = nx;
						_sherbet_ime_pos[1] = ny;
						save_config();
					}
				}
			}
			ImGui::End();
			ImGui::PopStyleVar(3);
		}
	}

	// SHERBET: 렉카 쿨타임 — 게임 중엔 작은 창 자리에 '하은(210) 1:42'. 창을 열면 창 안에 같은 줄이 있으니 여기선 안 그린다.
	if (!_show_overlay && !_sherbet_side_cool.empty())
		sherbet_draw_side_cool_hud();

	// SHERBET: HUD 돋보기 영역 잡기 — 화면 위에서 직접 드래그해 사각형을 정한다.
	//
	// ⚠️ **반드시 오버레이가 열려 있어야 한다.** 처음엔 "닫고 드래그" 로 만들었는데 셋 다 어긋난다:
	//    1) `imgui_io.MouseDrawCursor = _show_overlay && …` (이 파일 1142행) → 닫으면 **커서가 안 그려진다.**
	//       어디를 잡는지 보이지 않는다.
	//    2) `block_input = _input_processing_mode != 0 && (_show_overlay || …)` (2490행) → 닫으면 좌클릭이
	//       **게임으로 간다. 영역 잡다가 실제로 총이 나간다.**
	//    3) FiveM 마우스룩이 커서를 화면 중앙에 고정하므로 IO.MousePos 가 아예 안 움직인다.
	//    이 저장소의 기존 화면 드래그(비교 분할선 1335행, OSD)도 전부 show_overlay 게이트다.
	// 오버레이가 열려 있으면 입력 처리 기본값(_input_processing_mode = 2)이 게임 입력을 통째로
	// 막아 주므로 오발 위험도 없다. 잡는 동안에는 아래 draw_gui 본문이 Sherbet 창을 그리지 않아
	// 화면 전체가 보인다(창이 HUD 를 가리지 않게).
	if (_sherbet_mag_picking && _input != nullptr && _show_overlay)
	{
		const ImGuiViewport *const pk_vp = ImGui::GetMainViewport();
		const ImVec2 pk_m = _imgui_context->IO.MousePos;
		const float pk_nx = pk_vp->Size.x > 1.0f ? (pk_m.x - pk_vp->Pos.x) / pk_vp->Size.x : 0.0f;
		const float pk_ny = pk_vp->Size.y > 1.0f ? (pk_m.y - pk_vp->Pos.y) / pk_vp->Size.y : 0.0f;

		if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !_imgui_context->IO.WantCaptureMouse)
		{
			_sherbet_mag_drag[0] = pk_nx;
			_sherbet_mag_drag[1] = pk_ny;
		}
		if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !_imgui_context->IO.WantCaptureMouse)
		{
			// 끄는 동안 실시간으로 보여 준다(뒤집어 끌어도 from_drag 가 바로잡는다).
			const sherbet::mag::rect pk_r =
				sherbet::mag::from_drag(_sherbet_mag_drag[0], _sherbet_mag_drag[1], pk_nx, pk_ny);
			ImDrawList *const pk = ImGui::GetForegroundDrawList();
			const ImVec2 a(pk_vp->Pos.x + pk_r.x * pk_vp->Size.x, pk_vp->Pos.y + pk_r.y * pk_vp->Size.y);
			const ImVec2 b(a.x + pk_r.w * pk_vp->Size.x, a.y + pk_r.h * pk_vp->Size.y);
			pk->AddRectFilled(a, b, IM_COL32(120, 200, 255, 60));
			pk->AddRect(a, b, IM_COL32(120, 200, 255, 255), 0.0f, 0, 2.0f);
		}
		if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !_imgui_context->IO.WantCaptureMouse)
		{
			const sherbet::mag::rect pk_done =
				sherbet::mag::from_drag(_sherbet_mag_drag[0], _sherbet_mag_drag[1], pk_nx, pk_ny);
			// ⚠️ 실수로 클릭만 한 경우를 확정하지 않는다. sanitize 가 최소 크기를 만들어 주므로
			//    크래시는 없지만, 사용자는 "엉뚱한 데가 확대됨" 을 보게 된다.
			// ⚠️⚠️ **거부하면 반드시 알린다.** 처음엔 else 없이 그냥 무시했는데, 사용자에게는
			//      "드래그해도 아무 일이 안 일어남" 으로 보였다 — 실제 신고가 그것이었다.
			//      조용한 거부는 고장과 구분되지 않는다.
			if (sherbet::mag::is_usable(pk_done, static_cast<int>(_width), static_cast<int>(_height)))
			{
				_sherbet_mag_rect = sherbet::mag::sanitize(pk_done);
				_sherbet_mag_active_preset = -1; // 새로 잡았다 — 더는 그 프리셋이 아니다
				_sherbet_mag_cap_res[0] = static_cast<int>(_width);
				_sherbet_mag_cap_res[1] = static_cast<int>(_height);
				_sherbet_mag_picking = false;
				_sherbet_mag_on = true; // 잡았으면 바로 보여 준다
				save_config();
			}
			else
			{
				_sherbet_mag_pick_msg = 3.0f; // 잡기 모드를 유지한 채 안내만 띄운다
			}
		}
		if (_sherbet_mag_pick_msg > 0.0f)
			_sherbet_mag_pick_msg -= _imgui_context->IO.DeltaTime;
		// 취소 — 우클릭이나 Esc. (잡는 동안 Sherbet 창을 안 그리므로 버튼으로 나갈 길이 없다.)
		if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsKeyPressed(ImGuiKey_Escape))
			_sherbet_mag_picking = false;

		// 안내 — 창이 없으니 화면에 직접 띄운다.
		{
			// 너무 작게 끌어 거부됐으면 그 이유를 대신 띄운다 — 조용히 무시하면 고장으로 보인다.
			static const char *const kPickTooSmall =
				"\xEB\x84\x88\xEB\xAC\xB4 \xEC\x9E\x91\xEC\x95\x84\xEC\x9A\x94 \xE2\x80\x94 \xEC\xA1\xB0\xEA\xB8\x88 \xEB\x8D\x94 \xED\x81\xAC\xEA\xB2\x8C \xEB\x81\x8C\xEC\x96\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"; // "너무 작아요 — 조금 더 크게 끌어 주세요"
			static const char *const kPickHint =
				"\xED\x99\x95\xEB\x8C\x80\xED\x95\x98\xEA\xB3\xA0 \xEC\x8B\xB6\xEC\x9D\x80 \xEA\xB3\xB3\xEC\x9D\x84 \xEB\x93\x9C\xEB\x9E\x98\xEA\xB7\xB8\xED\x95\x98\xEC\x84\xB8\xEC\x9A\x94" " \xC2\xB7 " "\xEC\xB7\xA8\xEC\x86\x8C\xEB\x8A\x94 \xEC\x9A\xB0\xED\x81\xB4\xEB\xA6\xAD/Esc"; // "확대하고 싶은 곳을 드래그하세요 · 취소는 우클릭/Esc"
			ImDrawList *const hint = ImGui::GetForegroundDrawList();
			const float hs = _imgui_context->Style.FontSizeBase * 1.2f;
			const char *const pk_msg = (_sherbet_mag_pick_msg > 0.0f) ? kPickTooSmall : kPickHint;
			const ImVec2 hts = _sherbet_title_font->CalcTextSizeA(hs, FLT_MAX, 0.0f, pk_msg);
			const ImVec2 hp(pk_vp->Pos.x + (pk_vp->Size.x - hts.x) * 0.5f, pk_vp->Pos.y + pk_vp->Size.y * 0.06f);
			hint->AddRectFilled(ImVec2(hp.x - 16.0f, hp.y - 9.0f), ImVec2(hp.x + hts.x + 16.0f, hp.y + hts.y + 9.0f),
				IM_COL32(20, 22, 28, 225), 12.0f);
			hint->AddText(_sherbet_title_font, hs, hp, (_sherbet_mag_pick_msg > 0.0f)
				? IM_COL32(255, 180, 90, 255) : IM_COL32(235, 240, 250, 255), pk_msg);
		}
	}

	// SHERBET: 귓속말 버튼 자리 잡기 — 표시(작은 틀)를 끌어다 게임의 귓속말 버튼 위에 놓는다. 그 틀이 곧 클릭을 알아보는 자리다.
	// 돋보기 영역 잡기와 같은 구조: 오버레이는 열린 채(게임 입력은 막힌다) 큰 메뉴만 숨겨서 게임 화면이 다 보이게 한다.
	// 처음 뜰 때 화면이 어두워지며 큰 고리가 표시로 좁혀 들어온다 — 설명을 안 읽어도 무엇을 옮길지 눈에 들어오게(정렬 요청).
	if (_sherbet_ime_whisper_placing && !_show_overlay)
		_sherbet_ime_whisper_placing = false; // Home 으로 닫았다 — 취소
	if (_sherbet_ime_whisper_placing)
	{
		const sherbet::theme &wp_t = sherbet::active_theme();
		const ImGuiViewport *const wp_vp = ImGui::GetMainViewport();
		const bool wp_first = _sherbet_ime_whisper_intro <= 0.0f;
		_sherbet_ime_whisper_intro += ImMax(imgui_io.DeltaTime, 0.0001f);
		const float wp_time = _sherbet_ime_whisper_intro;

		if (wp_first)
		{
			// 잡아 둔 자리가 있으면 거기서, 없으면 화면 한가운데에 버튼만 한 크기로 시작한다.
			float wp_w = _sherbet_ime_whisper_area[2] * wp_vp->Size.x, wp_h = _sherbet_ime_whisper_area[3] * wp_vp->Size.y;
			ImVec2 wp_pos(wp_vp->Pos.x + _sherbet_ime_whisper_area[0] * wp_vp->Size.x, wp_vp->Pos.y + _sherbet_ime_whisper_area[1] * wp_vp->Size.y);
			if (wp_w < 1.0f || wp_h < 1.0f)
			{
				wp_w = wp_h = ImMax(32.0f, wp_vp->Size.y * 0.035f);
				wp_pos = ImVec2(wp_vp->Pos.x + (wp_vp->Size.x - wp_w) * 0.5f, wp_vp->Pos.y + (wp_vp->Size.y - wp_h) * 0.5f);
			}
			ImGui::SetNextWindowPos(wp_pos);
			ImGui::SetNextWindowSize(ImVec2(wp_w, wp_h));
		}
		ImGui::SetNextWindowSizeConstraints(ImVec2(18.0f, 18.0f), ImVec2(wp_vp->Size.x * 0.5f, wp_vp->Size.y * 0.5f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_ResizeGrip, sherbet::with_alpha(wp_t.accent, 230));
		ImGui::PushStyleColor(ImGuiCol_ResizeGripHovered, sherbet::with_alpha(wp_t.accent, 255));
		ImGui::PushStyleColor(ImGuiCol_ResizeGripActive, sherbet::with_alpha(wp_t.accent, 255));
		ImVec2 wp_p0, wp_sz;
		// 끌어서 옮기고, 모서리를 끌어 크기를 맞춘다(창 크기 조절 그대로).
		ImGui::Begin("##sherbet_whisper_mark", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
			ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBackground);
		{
			wp_p0 = ImGui::GetWindowPos();
			wp_sz = ImGui::GetWindowSize();
			ImDrawList *const wp_dl = ImGui::GetWindowDrawList();
			const ImVec2 wp_p1(wp_p0.x + wp_sz.x, wp_p0.y + wp_sz.y);
			wp_dl->AddRectFilled(wp_p0, wp_p1, sherbet::with_alpha(wp_t.accent, 55), 6.0f);
			wp_dl->AddRect(wp_p0, wp_p1, sherbet::with_alpha(wp_t.accent, 255), 6.0f, 0, 2.5f);
			ImGui::Dummy(wp_sz);
			if (ImGui::IsWindowHovered())
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
		}
		ImGui::End();
		ImGui::PopStyleColor(3);
		ImGui::PopStyleVar(3);

		const ImVec2 wp_c(wp_p0.x + wp_sz.x * 0.5f, wp_p0.y + wp_sz.y * 0.5f);
		const float wp_r1 = sqrtf(wp_sz.x * wp_sz.x + wp_sz.y * wp_sz.y) * 0.5f + 14.0f; // 표시를 감싸는 고리
		ImDrawList *const wp_fg = ImGui::GetForegroundDrawList();
		constexpr float kWpIn = 0.75f, kWpHold = 0.35f, kWpOut = 0.6f;
		if (wp_time < kWpIn + kWpHold + kWpOut)
		{
			// 화면 전체가 어둡고, 밝은 구멍이 화면만 한 크기에서 표시로 좁혀 들어온다. 다 좁혀지면 어둠이 걷힌다.
			const float wp_k = ImSaturate(wp_time / kWpIn);
			const float wp_ease = 1.0f - (1.0f - wp_k) * (1.0f - wp_k) * (1.0f - wp_k);
			const float wp_r0 = ImMax(wp_vp->Size.x, wp_vp->Size.y) * 0.6f;
			const float wp_r = wp_r0 + (wp_r1 - wp_r0) * wp_ease;
			const float wp_fade = wp_time < kWpIn + kWpHold ? 1.0f : 1.0f - (wp_time - kWpIn - kWpHold) / kWpOut;
			const float wp_wide = (wp_vp->Size.x + wp_vp->Size.y) * 2.0f; // 고리 바깥을 화면 끝까지 덮는 두께
			wp_fg->AddCircle(wp_c, wp_r + wp_wide * 0.5f, IM_COL32(0, 0, 0, static_cast<int>(175.0f * wp_fade)), 96, wp_wide);
			wp_fg->AddCircle(wp_c, wp_r, sherbet::with_alpha(wp_t.accent, static_cast<ImU32>(255.0f * wp_fade)), 96, 5.0f);
		}
		else
		{
			// 그 뒤로는 표시 둘레에서 고리가 잔잔하게 퍼져 나간다 — 옮기다가도 어디 있는지 놓치지 않게.
			const float wp_p = fmodf(wp_time, 1.6f) / 1.6f;
			wp_fg->AddCircle(wp_c, wp_r1 + 22.0f * wp_p, sherbet::with_alpha(wp_t.accent, static_cast<ImU32>(200.0f * (1.0f - wp_p))), 64, 2.5f);
		}

		// 안내 — 표시 바로 아래(자리가 없으면 위)에 큰 글씨로 한 줄. 표시를 끌면 같이 따라간다.
		static const char *const kWpTitle =
			"\xEC\x9D\xB4\xEA\xB1\xB8 \xEA\xB7\x93\xEC\x86\x8D\xEB\xA7\x90 \xEB\xB2\x84\xED\x8A\xBC \xEC\x9C\x84\xEB\xA1\x9C \xEC\x98\xAE\xEA\xB2\xA8 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94!"; // "이걸 귓속말 버튼 위로 옮겨 주세요!"
		static const char *const kWpSub =
			"\xEB\xAA\xA8\xEC\x84\x9C\xEB\xA6\xAC\xEB\xA5\xBC \xEB\x81\x8C\xEB\xA9\xB4 \xED\x81\xAC\xEA\xB8\xB0\xEB\xA5\xBC \xEB\xA7\x9E\xEC\xB6\x9C \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94"; // "모서리를 끌면 크기를 맞출 수 있어요"
		static const char *const kWpHelp =
			"\xEA\xB7\x93\xEC\x86\x8D\xEB\xA7\x90 \xEB\xB2\x84\xED\x8A\xBC\xEC\x9D\xB4 \xEC\x95\x88 \xEB\xB3\xB4\xEC\x9D\xB4\xEB\xA9\xB4 \xEC\xB7\xA8\xEC\x86\x8C\xED\x95\x98\xEA\xB3\xA0, \xEA\xB2\x8C\xEC\x9E\x84\xEC\x97\x90\xEC\x84\x9C \xEC\xB1\x84\xED\x8C\x85(T)\xEC\x9D\x84 \xEC\x97\xB0 \xEB\x8B\xA4\xEC\x9D\x8C \xEB\x8B\xA4\xEC\x8B\x9C \xEB\x88\x8C\xEB\x9F\xAC \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"; // "귓속말 버튼이 안 보이면 취소하고, 게임에서 채팅(T)을 연 다음 다시 눌러 주세요"
		ImFont *const wp_font = ImGui::GetFont();
		const float wp_ts = _imgui_context->Style.FontSizeBase * 2.2f;  // 상수 배율 — 동적 아틀라스 재굽기 방지
		const float wp_ss = _imgui_context->Style.FontSizeBase * 1.15f;
		const ImVec2 wp_tsz = _sherbet_title_font->CalcTextSizeA(wp_ts, FLT_MAX, 0.0f, kWpTitle);
		const ImVec2 wp_ssz = wp_font->CalcTextSizeA(wp_ss, FLT_MAX, 0.0f, kWpSub);
		const float wp_box_w = ImMax(wp_tsz.x, wp_ssz.x) + 40.0f, wp_box_h = wp_tsz.y + wp_ssz.y + 28.0f;
		const float wp_btn_h = ImGui::GetFrameHeight() + 28.0f; // 아래 버튼 줄 자리
		const float wp_bx = ImClamp(wp_c.x - wp_box_w * 0.5f, wp_vp->Pos.x + 8.0f, ImMax(wp_vp->Pos.x + 8.0f, wp_vp->Pos.x + wp_vp->Size.x - wp_box_w - 8.0f));
		float wp_by = wp_p0.y + wp_sz.y + 26.0f;
		if (wp_by + wp_box_h + wp_btn_h > wp_vp->Pos.y + wp_vp->Size.y - 8.0f)
			wp_by = wp_p0.y - 26.0f - wp_box_h - wp_btn_h;
		wp_fg->AddRectFilled(ImVec2(wp_bx, wp_by), ImVec2(wp_bx + wp_box_w, wp_by + wp_box_h), IM_COL32(20, 22, 28, 235), 14.0f);
		wp_fg->AddText(_sherbet_title_font, wp_ts, ImVec2(wp_bx + (wp_box_w - wp_tsz.x) * 0.5f, wp_by + 10.0f), IM_COL32(255, 255, 255, 255), kWpTitle);
		wp_fg->AddText(wp_font, wp_ss, ImVec2(wp_bx + (wp_box_w - wp_ssz.x) * 0.5f, wp_by + 16.0f + wp_tsz.y), IM_COL32(200, 206, 220, 255), kWpSub);
		{
			const float wp_hs = _imgui_context->Style.FontSizeBase * 1.2f;
			const ImVec2 wp_hsz = _sherbet_title_font->CalcTextSizeA(wp_hs, FLT_MAX, 0.0f, kWpHelp);
			const ImVec2 wp_hp(wp_vp->Pos.x + (wp_vp->Size.x - wp_hsz.x) * 0.5f, wp_vp->Pos.y + wp_vp->Size.y * 0.06f);
			wp_fg->AddRectFilled(ImVec2(wp_hp.x - 16.0f, wp_hp.y - 9.0f), ImVec2(wp_hp.x + wp_hsz.x + 16.0f, wp_hp.y + wp_hsz.y + 9.0f), IM_COL32(20, 22, 28, 225), 12.0f);
			wp_fg->AddText(_sherbet_title_font, wp_hs, wp_hp, IM_COL32(235, 240, 250, 255), kWpHelp);
		}

		// [완료] [취소] — 안내 바로 아래. Esc 도 취소다.
		sherbet::apply_style(_imgui_context->Style, wp_t);
		ImGui::SetNextWindowPos(ImVec2(wp_bx + wp_box_w * 0.5f, wp_by + wp_box_h + 8.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
		ImGui::Begin("##sherbet_whisper_btns", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing);
		const bool wp_ok = sherbet::pill_button(ICON_FK_OK "  " "\xEC\x99\x84\xEB\xA3\x8C##wp_ok", true); // "완료"
		ImGui::SameLine();
		const bool wp_cancel = sherbet::pill_button("\xEC\xB7\xA8\xEC\x86\x8C##wp_cancel", false) || ImGui::IsKeyPressed(ImGuiKey_Escape); // "취소"
		ImGui::End();

		if (wp_ok && wp_vp->Size.x > 1.0f && wp_vp->Size.y > 1.0f)
		{
			_sherbet_ime_whisper_area[0] = ImClamp((wp_p0.x - wp_vp->Pos.x) / wp_vp->Size.x, 0.0f, 1.0f);
			_sherbet_ime_whisper_area[1] = ImClamp((wp_p0.y - wp_vp->Pos.y) / wp_vp->Size.y, 0.0f, 1.0f);
			_sherbet_ime_whisper_area[2] = ImClamp(wp_sz.x / wp_vp->Size.x, 0.0f, 1.0f);
			_sherbet_ime_whisper_area[3] = ImClamp(wp_sz.y / wp_vp->Size.y, 0.0f, 1.0f);
			_sherbet_ime_whisper_on = true;
			_sherbet_ime_whisper_placing = false;
			save_config();
		}
		else if (wp_cancel)
		{
			_sherbet_ime_whisper_placing = false;
		}
	}

	// SHERBET: HUD 돋보기 — 지난 프레임에 잘라 둔 조각을 확대해 그린다.
	// 좌표 계산은 sherbet_magnifier.hpp(맥에서 해상도별 단위테스트됨)가 한다.
	if (_sherbet_mag_on && _sherbet_mag_srv != 0 && _sherbet_mag_tex_w > 0)
	{
		const ImGuiViewport *const mg_vp = ImGui::GetMainViewport();
		const float mg_zoom = sherbet::mag::clamp_zoom(_sherbet_mag_zoom);
		const float mg_w = _sherbet_mag_tex_w * mg_zoom;
		const float mg_h = _sherbet_mag_tex_h * mg_zoom;
		float mg_x = 0.0f, mg_y = 0.0f;
		sherbet::mag::dest_pos(_sherbet_mag_anchor[0], _sherbet_mag_anchor[1], mg_w, mg_h,
			static_cast<int>(mg_vp->Size.x), static_cast<int>(mg_vp->Size.y), mg_x, mg_y);
		const ImVec2 mg_p0(mg_vp->Pos.x + mg_x, mg_vp->Pos.y + mg_y);
		const ImVec2 mg_p1(mg_p0.x + mg_w, mg_p0.y + mg_h);
		const int mg_a = static_cast<int>(ImClamp(_sherbet_mag_opacity, 0.0f, 1.0f) * 255.0f);
		// 메뉴가 열려 있으면 **메뉴 뒤에** 그린다. 앞(Foreground)에 그리면 배율을 키운 확대창이
		// 메뉴를 덮어 설정을 만질 수 없었다(사용자 보고). 메뉴가 닫히면 다시 맨 앞이다.
		ImDrawList *const mg = _show_overlay ? ImGui::GetBackgroundDrawList() : ImGui::GetForegroundDrawList();
		// ⚠️ **테두리를 먼저 그린다.** 확대한 내용이 어두우면(기본 영역이 어두운 화면 구석이면
		//    흔하다) 그림만으로는 켜졌는지조차 알 수 없다 — 실제로 "켜도 아무것도 안 뜬다" 는
		//    신고로 나타났다. 틀이 보이면 최소한 "켜졌고 여기를 보고 있다" 는 것이 전달된다.
		const sherbet::theme &mg_t = sherbet::active_theme();
		mg->AddRectFilled(ImVec2(mg_p0.x - 3.0f, mg_p0.y - 3.0f), ImVec2(mg_p1.x + 3.0f, mg_p1.y + 3.0f),
			sherbet::with_alpha(mg_t.panel, static_cast<int>(200 * ImClamp(_sherbet_mag_opacity, 0.0f, 1.0f))), 8.0f);
		mg->AddImage(_sherbet_mag_srv.handle, mg_p0, mg_p1, ImVec2(0, 0), ImVec2(1, 1),
			IM_COL32(255, 255, 255, mg_a));
		mg->AddRect(ImVec2(mg_p0.x - 3.0f, mg_p0.y - 3.0f), ImVec2(mg_p1.x + 3.0f, mg_p1.y + 3.0f),
			sherbet::with_alpha(mg_t.accent, static_cast<int>(230 * ImClamp(_sherbet_mag_opacity, 0.0f, 1.0f))), 8.0f, 0, 2.0f);

	}

	// SHERBET: 커스텀 조준점 — 화면 중앙(+오프셋)에 커스텀 이미지 또는 내장 도형을 그린다.
	// ForegroundDrawList 라 항상 최상단에 보이며, 렌더 파이프라인은 건드리지 않는다.
	if (_sherbet_crosshair_on)
	{
		if (_sherbet_crosshair_dirty)
			sherbet_load_crosshair();

		const ImGuiViewport *const xh_vp = ImGui::GetMainViewport();
		const ImVec2 c(xh_vp->Pos.x + xh_vp->Size.x * 0.5f + _sherbet_crosshair_off[0],
		               xh_vp->Pos.y + xh_vp->Size.y * 0.5f + _sherbet_crosshair_off[1]);
		ImDrawList *const xh = ImGui::GetForegroundDrawList();
		const float op = ImClamp(_sherbet_crosshair_opacity, 0.0f, 1.0f);

		if (_sherbet_crosshair_builtin == 0 && _sherbet_crosshair_srv != 0 && _sherbet_crosshair_w > 0)
		{
			const float iw = _sherbet_crosshair_size;
			const float ih = iw * static_cast<float>(_sherbet_crosshair_h) / static_cast<float>(_sherbet_crosshair_w);
			const ImU32 tint = IM_COL32(255, 255, 255, static_cast<int>(op * 255.0f));
			xh->AddImage(_sherbet_crosshair_srv.handle, ImVec2(c.x - iw * 0.5f, c.y - ih * 0.5f), ImVec2(c.x + iw * 0.5f, c.y + ih * 0.5f), ImVec2(0, 0), ImVec2(1, 1), tint);
		}
		else
		{
			const ImU32 col = IM_COL32(
				static_cast<int>(_sherbet_crosshair_col[0] * 255.0f), static_cast<int>(_sherbet_crosshair_col[1] * 255.0f),
				static_cast<int>(_sherbet_crosshair_col[2] * 255.0f), static_cast<int>(_sherbet_crosshair_col[3] * op * 255.0f));
			const float s = _sherbet_crosshair_size * 0.5f; // 반길이/반지름
			const float g = _sherbet_crosshair_gap;
			const float th = ImMax(1.0f, _sherbet_crosshair_thick);
			const bool draw_cross = (_sherbet_crosshair_builtin == 2 || _sherbet_crosshair_builtin == 4);
			const bool draw_dot   = (_sherbet_crosshair_builtin == 1 || _sherbet_crosshair_builtin == 4);
			const bool draw_circle = (_sherbet_crosshair_builtin == 3);
			if (draw_cross)
			{
				xh->AddLine(ImVec2(c.x - s, c.y), ImVec2(c.x - g, c.y), col, th);
				xh->AddLine(ImVec2(c.x + g, c.y), ImVec2(c.x + s, c.y), col, th);
				xh->AddLine(ImVec2(c.x, c.y - s), ImVec2(c.x, c.y - g), col, th);
				xh->AddLine(ImVec2(c.x, c.y + g), ImVec2(c.x, c.y + s), col, th);
			}
			if (draw_circle)
				xh->AddCircle(c, s, col, 0, th);
			if (draw_dot)
				xh->AddCircleFilled(c, ImMax(1.5f, th), col);
		}
	}

	// SHERBET: 발로란트급 조준점 — 위의 「클래식」 조준점과 별개 토글이고, 같은
	// ForegroundDrawList 에 오버레이 게이트 바깥에서 그린다(렌더 파이프라인 무영향).
	//
	// **여기에는 산술이 없다.** 어떤 사각형이 어디에 있는지는 sherbet_crosshair.hpp 가
	// 전부 정하고(설계 §3), 이 블록은 그 목록을 순서대로 AddRectFilled 로 옮기기만 한다.
	// 그래야 좌표 판정 100% 가 맥에서 단위테스트된다(tools/sherbet_crosshair_test.cpp).
	if (_sherbet_val_on)
	{
		// §3.1 좌표계. 모든 좌표는 **정수 픽셀**이다 — 서브픽셀 좌표를 쓰면 텍셀 블렌딩이
		// 생겨 발로란트의 하드 에지가 사라진다. 절대 픽셀이므로 DPI 스케일을 곱하지 않는다(§0.4).
		const ImGuiViewport *const val_vp = ImGui::GetMainViewport();
		const int val_cx = static_cast<int>(std::floor(val_vp->Pos.x + val_vp->Size.x * 0.5f));
		const int val_cy = static_cast<int>(std::floor(val_vp->Pos.y + val_vp->Size.y * 0.5f));

		// ── §4 오차 애니메이션 ─────────────────────────────────────────────
		// 게임 메모리는 읽지 않는다. 이미 후킹 중인 WASD·좌클릭만 본다 — 그래서 근사이고,
		// 가장 크게 어긋나는 항목(캐릭터 속도 대신 키 입력)은 「에임」 탭이 글로 설명한다.
		// 판정은 전부 sherbet_crosshair.hpp 안에서 끝난다. 여기는 입력을 모아 넘길 뿐이다.
		if (_sherbet_val_err_on && _input != nullptr)
		{
			// 일시정지 핫키(§4.4 #2) — 게임 내 채팅 상태를 알 수 없어서 필요한 장치다.
			if (_sherbet_val_key_pause[0] != 0)
			{
				const bool pk = _input->is_key_down(_sherbet_val_key_pause[0]);
				if (pk && !_sherbet_val_pause_prev)
					_sherbet_val_err_paused = !_sherbet_val_err_paused;
				_sherbet_val_pause_prev = pk;
			}

			sherbet::crosshair::error_input ei;
			ei.dt = imgui_io.DeltaTime;
			ei.fwd = _input->is_key_down(_sherbet_val_key_fwd[0]);
			ei.back = _input->is_key_down(_sherbet_val_key_back[0]);
			ei.left = _input->is_key_down(_sherbet_val_key_left[0]);
			ei.right = _input->is_key_down(_sherbet_val_key_right[0]);
			ei.walk_key = _sherbet_val_key_walk[0] != 0 && _input->is_key_down(_sherbet_val_key_walk[0]);
			ei.fire = _input->is_mouse_button_down(0);
			// 오버레이가 열려 있으면 WASD 도 클릭도 UI 조작이지 사격이 아니다.
			ei.paused = _sherbet_val_err_paused || _show_overlay;
			sherbet::crosshair::update_error(_sherbet_val_err, _sherbet_val_tune, ei);
		}
		else
		{
			// 꺼져 있으면 상태를 초기화해 둔다 — 다시 켰을 때 옛날 오차가 남아 있으면 안 된다.
			_sherbet_val_err = sherbet::crosshair::error_state();
		}

		// FiveM 에는 ADS/스나이퍼 개념이 없으므로 Primary 만 그린다(설계 §5).
		// A/S 섹션은 파싱·보관·재출력만 한다.
		// 오차가 꺼져 있으면 error_state 가 전부 0 이라 정적 조준점과 **완전히 같은 결과**가 나온다.
		sherbet::crosshair::build_crosshair_animated(
			_sherbet_val_profile.primary, val_cx, val_cy, _sherbet_val_err, _sherbet_val_tune, _sherbet_val_quads);

		// §3.1 AddRectFilled(rounding 0) 만 쓴다. 축 정렬 사각형은 ImGui 의 AA 경로를
		// 타지 않으므로 ImDrawListFlags_AntiAliased* 를 만질 필요가 없다.
		// AddLine/AddCircle 은 절대 쓰지 않는다 — 좌표 중심 기준 + AA 라 홀수 두께에서
		// 반픽셀이 생긴다(위 클래식 조준점이 그래서 "비슷한데 다르다").
		ImDrawList *const val_dl = ImGui::GetForegroundDrawList();
		for (const sherbet::crosshair::quad &q : _sherbet_val_quads)
			val_dl->AddRectFilled(
				ImVec2(static_cast<float>(q.r.x), static_cast<float>(q.r.y)),
				ImVec2(static_cast<float>(q.r.x + q.r.w), static_cast<float>(q.r.y + q.r.h)),
				IM_COL32(q.color.r, q.color.g, q.color.b, q.alpha), 0.0f);
	}

	// SHERBET: 실시간 궤적(토글 ①). 조준점과 같은 ForegroundDrawList 라 오버레이를 열지
	// 않아도 그려지고, 렌더 파이프라인은 건드리지 않는다.
	// ⚠️ 이동을 읽을 수 없는 게임에서는 그리지 않는다 — 점이 전부 원점에 겹쳐 한 덩어리로
	//    보일 뿐이라 "고장난 것"처럼 읽힌다. 이유는 「에임」 탭 진단이 글로 설명한다.
	// ⚠️ sherbet_spray_on 도 함께 본다 — 잠긴 상태에서 예전 기록이 화면에 남아 그려지면
	//    잠금이 UI 만 가린 게 된다(기록기가 멈춰도 history 는 세션에 남아 있을 수 있다).
	if (sherbet_spray_on && _sherbet_spray_live && _sherbet_spray_fade > 0.0f && _input != nullptr && _input->raw_mouse_available())
	{
		// 구간이 끝나도(마지막 발 후 gap 경과) 페이드아웃이 남아 있는 동안은 계속 보여준다.
		// 종료된 구간은 current() 가 아니라 history 의 맨 뒤에 있다.
		const sherbet::spray::segment *seg = _sherbet_spray.current();
		if (seg == nullptr && !_sherbet_spray.history().empty())
			seg = &_sherbet_spray.history().back();

		if (seg != nullptr && !seg->shots.empty())
		{
			const ImGuiViewport *const sp_vp = ImGui::GetMainViewport();
			const ImVec2 sc(sp_vp->Pos.x + sp_vp->Size.x * 0.5f, sp_vp->Pos.y + sp_vp->Size.y * 0.5f);
			ImDrawList *const sp = ImGui::GetForegroundDrawList();
			const sherbet::theme &sp_theme = sherbet::active_theme();
			// 페이드: 마지막 발사 직후 1.0 에서 2초에 걸쳐 0 으로.
			const float sp_a = ImClamp(_sherbet_spray_fade * 0.5f, 0.0f, 1.0f);
			const ImU32 sp_line = sherbet::with_alpha(sp_theme.accent, static_cast<ImU32>(sp_a * 210.0f));
			const ImU32 sp_dot = sherbet::with_alpha(sp_theme.accent2, static_cast<ImU32>(sp_a * 255.0f));
			// 마지막 발만 흰색 — 테마색이 배경과 비슷해도 '지금 여기'는 보여야 한다.
			const ImU32 sp_last = IM_COL32(255, 255, 255, static_cast<int>(sp_a * 255.0f));

			ImVec2 prev(0.0f, 0.0f);
			for (std::size_t i = 0; i < seg->shots.size(); ++i)
			{
				// raw 단위 → 픽셀. y 는 아래가 양수라 화면 좌표와 방향이 같다(총구를 내리면 아래로).
				const ImVec2 p(sc.x + seg->shots[i].x * _sherbet_spray_scale,
				               sc.y + seg->shots[i].y * _sherbet_spray_scale);
				if (i != 0)
					sp->AddLine(prev, p, sp_line, 2.0f);
				sp->AddCircleFilled(p, 3.0f, (i + 1 == seg->shots.size()) ? sp_last : sp_dot);
				prev = p;
			}
		}
	}

	// SHERBET: 에임 트레이너 — 카운트다운·표적·좌측 HUD. 오버레이가 닫혀 있을 때만 그린다.
	draw_sherbet_aim_overlay();

	// SHERBET(실험): 화면 이동 추정 숫자판. 조준점·궤적과 같은 ForegroundDrawList 라
	// **오버레이 게이트 바깥**이고, 그래서 오버레이를 닫은 채로 검증할 수 있다 —
	// 세 단계 검증은 전부 오버레이가 닫혀 있어야 성립한다(열려 있으면 게임이 마우스를
	// 못 받아 화면이 아예 안 움직인다). 메인 토글이 꺼져 있으면 그리지 않는다.
	if (_sherbet_motion_on && _sherbet_motion_hud && !_show_overlay && _sherbet_motion.count() > 0)
	{
		const ImGuiViewport *const mo_vp = ImGui::GetMainViewport();
		ImDrawList *const mo = ImGui::GetForegroundDrawList();
		const sherbet::motion::sample &s = _sherbet_motion.last();

		char l1[96], l2[96], l3[96], l4[96];
		snprintf(l1, sizeof(l1), "\xED\x99\x94\xEB\xA9\xB4   dx %+6.1f  dy %+6.1f", s.screen_dx, s.screen_dy);  // "화면"
		snprintf(l2, sizeof(l2), "\xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4 dx %+6.1f  dy %+6.1f", s.mouse_dx, s.mouse_dy); // "마우스"
		snprintf(l3, sizeof(l3), "\xEB\xB0\x98\xEB\x8F\x99   dx %+6.1f  dy %+6.1f", s.recoil_dx(), s.recoil_dy()); // "반동"
		snprintf(l4, sizeof(l4), "\xEC\x8B\xA0\xEB\xA2\xB0\xEB\x8F\x84 x %3.0f%%  y %3.0f%%", s.conf_x * 100.0f, s.conf_y * 100.0f); // "신뢰도"

		float tw = 0.0f;
		for (const char *t : { l1, l2, l3, l4 })
			tw = ImMax(tw, ImGui::CalcTextSize(t).x);

		const float lh = ImGui::GetTextLineHeightWithSpacing();
		const float pad = 10.0f, plot_h = 44.0f;
		const ImVec2 p0(mo_vp->Pos.x + 24.0f, mo_vp->Pos.y + mo_vp->Size.y * 0.28f);
		const ImVec2 p1(p0.x + tw + pad * 2.0f, p0.y + lh * 4.0f + plot_h + pad * 2.0f);

		mo->AddRectFilled(p0, p1, IM_COL32(12, 12, 16, 170), 10.0f);
		const sherbet::theme &mo_t = sherbet::active_theme();
		mo->AddText(ImVec2(p0.x + pad, p0.y + pad), IM_COL32(235, 235, 235, 235), l1);
		mo->AddText(ImVec2(p0.x + pad, p0.y + pad + lh), IM_COL32(180, 180, 180, 225), l2);
		mo->AddText(ImVec2(p0.x + pad, p0.y + pad + lh * 2.0f), sherbet::with_alpha(mo_t.accent, 255), l3);
		mo->AddText(ImVec2(p0.x + pad, p0.y + pad + lh * 3.0f), IM_COL32(170, 170, 170, 210), l4);

		// 미니 그래프 — 반동 dy. 한 발 쏠 때 위로 튀는지가 여기서 바로 보인다.
		// dy 는 아래가 + 이고 화면 좌표도 아래가 + 라, 그대로 더하면 위로 튄 것이 위로 나온다.
		const int n = _sherbet_motion.count();
		const int show = n > 120 ? 120 : n;
		const float gy0 = p0.y + pad + lh * 4.0f, gy1 = gy0 + plot_h;
		const float gmid = (gy0 + gy1) * 0.5f;
		mo->AddLine(ImVec2(p0.x + pad, gmid), ImVec2(p1.x - pad, gmid), IM_COL32(255, 255, 255, 45));
		if (show >= 2)
		{
			float peak = 6.0f;
			for (int i = n - show; i < n; ++i)
				peak = ImMax(peak, std::abs(_sherbet_motion.at(i).recoil_dy()));
			const float sy = (plot_h * 0.5f - 3.0f) / peak;
			const float stepx = (tw) / static_cast<float>(show - 1);
			for (int i = n - show + 1; i < n; ++i)
			{
				const sherbet::motion::sample &a = _sherbet_motion.at(i - 1);
				const sherbet::motion::sample &b = _sherbet_motion.at(i);
				const int k = i - (n - show);
				const float xa = p0.x + pad + stepx * static_cast<float>(k - 1);
				const float xb = p0.x + pad + stepx * static_cast<float>(k);
				const bool ok = ImMin(a.conf_y, b.conf_y) > 0.25f;
				mo->AddLine(ImVec2(xa, gmid + a.recoil_dy() * sy), ImVec2(xb, gmid + b.recoil_dy() * sy),
					ok ? IM_COL32(255, 255, 255, 230) : IM_COL32(140, 140, 140, 110), ok ? 1.8f : 1.0f);
			}
		}
	}

	// Reset input source to mouse when the cursor is moved
	if (_input != nullptr && (_input->mouse_movement_delta_x() != 0 || _input->mouse_movement_delta_y() != 0))
		_imgui_context->NavInputSource = ImGuiInputSource_Mouse;

#if RESHADE_LOCALIZATION
	const std::string prev_language = resources::set_current_language(_selected_language);
	_current_language = resources::get_current_language();
#endif

	ImVec2 viewport_offset = ImVec2(0, 0);
	const bool show_spinner = _reload_count > 1 && _tutorial_index != 0;

	// Create ImGui widgets and windows
	if (show_splash_window && !(show_spinner && show_overlay))
	{
		// SHERBET: 테마색 둥근 패널 스플래시 (기본 회색 바 → 브랜드 패널)
		const sherbet::theme &splash_theme = sherbet::default_theme();
		ImGui::SetNextWindowPos(_imgui_context->Style.WindowPadding);
		// 전체 폭 배너 — 좁게 자르면 긴 문구가 잘려서 안 예쁨(사용자 피드백)
		ImGui::SetNextWindowSize(ImVec2(imgui_io.DisplaySize.x - 20.0f, 0.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
		ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(splash_theme.text));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(sherbet::with_alpha(splash_theme.panel, show_spinner ? 0x00u : 0xE6u)));
		ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(splash_theme.border));
		ImGui::Begin("Splash Window", nullptr,
			ImGuiWindowFlags_NoDecoration |
			ImGuiWindowFlags_NoNav |
			ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoInputs |
			ImGuiWindowFlags_NoSavedSettings |
			ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_NoFocusOnAppearing);

		if (show_spinner)
		{
			imgui::spinner((_effects.size() - _reload_remaining_effects) / float(_effects.size()), 16.0f * ImGui::GetFontSize() / 13, 10.0f * ImGui::GetFontSize() / 13);
		}
		else
		{
			// SHERBET 리브랜드 스플래시 제목 (타이틀 폰트 + 액센트 색)
			ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.5f);
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(splash_theme.accent));
			const std::string splash_owner = sherbet::auth::effective_owner_name(_sherbet_auth);
			if (!splash_owner.empty())
				ImGui::Text("Sherbet %s \xC2\xB7 %s\xEB\x8B\x98\xEC\x9D\x84 \xEC\x9C\x84\xED\x95\x9C \xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80", splash_theme.display_name, splash_owner.c_str());
			else
				ImGui::Text("Sherbet %s \xC2\xB7 by \xEC\xA0\x95\xEB\xA0\xAC", splash_theme.display_name);
			ImGui::PopStyleColor();
			ImGui::PopFont();

			// 판매 제품이라 reshade.me 업데이트 안내는 숨기고, 디스코드만 노출
			ImGui::TextDisabled("\xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C: %s", SHERBET_DISCORD_URL); // "디스코드: ..."

			// (c) 부팅 스플래시 한 줄 — 오버레이를 한 번도 안 여는 구매자에게 도달하는 유일한 경로
			draw_sherbet_update_card(true);

			ImGui::Spacing();

			if (_reload_remaining_effects != 0 && _reload_remaining_effects != std::numeric_limits<size_t>::max())
			{
				ImGui::ProgressBar((_effects.size() - _reload_remaining_effects) / float(_effects.size()), ImVec2(ImGui::GetContentRegionAvail().x, 0), "");
				ImGui::SameLine(15);
				ImGui::Text(_(
					"Compiling (%zu effects remaining) ... "
					"This might take a while. The application could become unresponsive for some time."),
					_reload_remaining_effects.load());
			}
			else
			{
				ImGui::ProgressBar(0.0f, ImVec2(ImGui::GetContentRegionAvail().x, 0), "");
				ImGui::SameLine(15);

				if (_input == nullptr)
				{
					ImGui::TextColored(COLOR_YELLOW, _("No keyboard or mouse input available."));
					if (_input_gamepad != nullptr)
					{
						ImGui::SameLine();
						ImGui::TextColored(COLOR_YELLOW, _("Use gamepad instead: Press 'left + right shoulder + start button' to open the configuration overlay."));
					}
				}
				else if (_tutorial_index == 0)
				{
					const std::string label = _("ReShade is now installed successfully! Press '%s' to start the tutorial.");
					const size_t key_offset = label.find("%s");

					ImGui::TextUnformatted(label.c_str(), label.c_str() + key_offset);
					ImGui::SameLine(0.0f, 0.0f);
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
					ImGui::TextUnformatted(input::key_name(_overlay_key_data).c_str());
					ImGui::PopStyleColor();
					ImGui::SameLine(0.0f, 0.0f);
					ImGui::TextUnformatted(label.c_str() + key_offset + 2, label.c_str() + label.size());
					// SHERBET: 이 안내는 메뉴를 한 번 열 때까지 계속 떠 있다. "이거 어떻게 지워요" 문의가 왔다(티켓 사용법·화면 표시).
					ImGui::Text("'%s' \xED\x82\xA4\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEB\xA9\x94\xEB\x89\xB4\xEA\xB0\x80 \xEC\x97\xB4\xEB\xA6\xAC\xEA\xB3\xA0 \xEC\x9D\xB4 \xEC\x95\x88\xEB\x82\xB4\xEB\x8A\x94 \xEC\x82\xAC\xEB\x9D\xBC\xEC\xA0\xB8\xEC\x9A\x94", input::key_name(_overlay_key_data).c_str()); // "'…' 키를 누르면 메뉴가 열리고 이 안내는 사라져요"
				}
				else
				{
					const std::string label = _("Press '%s' to open the configuration overlay.");
					const size_t key_offset = label.find("%s");

					ImGui::TextUnformatted(label.c_str(), label.c_str() + key_offset);
					ImGui::SameLine(0.0f, 0.0f);
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
					ImGui::TextUnformatted(input::key_name(_overlay_key_data).c_str());
					ImGui::PopStyleColor();
					ImGui::SameLine(0.0f, 0.0f);
					ImGui::TextUnformatted(label.c_str() + key_offset + 2, label.c_str() + label.size());
				}
			}

			std::string error_message;
#if RESHADE_ADDON
			if (!addon_all_loaded)
				error_message += static_cast<std::string &&>(_("There were errors loading some add-ons.") + " ");
#endif
			if (!_last_reload_successful && sherbet_fx_errors_matter()) // SHERBET: 프리셋이 안 쓰는 효과의 실패만이면 빨간 오류를 띄우지 않는다
				error_message += static_cast<std::string &&>(_("There were errors loading some effects.") + " ");

			if (!error_message.empty())
			{
				error_message += static_cast<std::string &&>(_("Check the log for more details."));
				ImGui::Spacing();
				ImGui::TextColored(COLOR_RED, error_message.c_str());
			}
		}

		viewport_offset.y += ImGui::GetWindowHeight() + _imgui_context->Style.WindowPadding.x; // Add small space between windows

		ImGui::End();
		ImGui::PopStyleColor(3);
		ImGui::PopStyleVar(3);
	}

	if (show_message_window)
	{
		ImGui::SetNextWindowPos(_imgui_context->Style.WindowPadding + viewport_offset);
		ImGui::SetNextWindowSize(ImVec2(imgui_io.DisplaySize.x - 20.0f, 0.0f));
		ImGui::Begin("Message Window", nullptr,
			ImGuiWindowFlags_NoDecoration |
			ImGuiWindowFlags_NoNav |
			ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoInputs |
			ImGuiWindowFlags_NoSavedSettings |
			ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_NoFocusOnAppearing);

		if (!_preset_save_successful)
		{
			ImGui::TextColored(COLOR_RED, _("Unable to save configuration and/or current preset. Make sure file permissions are set up to allow writing to these paths and their parent directories:\n%s\n%s"), _config_path.u8string().c_str(), _current_preset_path.u8string().c_str());
		}
		else if (show_screenshot_message)
		{
			if (!_last_screenshot_save_successful)
				if (_screenshot_directory_creation_successful)
					ImGui::TextColored(COLOR_RED, _("Unable to save screenshot because of an internal error (the format may not be supported or the drive may be full)."));
				else
					ImGui::TextColored(COLOR_RED, _("Unable to save screenshot because path could not be created: %s"), (g_reshade_base_path / _screenshot_path).u8string().c_str());
			else
				ImGui::Text(_("Screenshot successfully saved to %s"), _last_screenshot_file.u8string().c_str());
		}
		else if (show_preset_transition_message)
		{
			ImGui::Text(_("Switching preset to %s ..."), _current_preset_path.stem().u8string().c_str());
		}

		viewport_offset.y += ImGui::GetWindowHeight() + _imgui_context->Style.WindowPadding.x; // Add small space between windows

		ImGui::End();
	}

	if (show_statistics_window && !show_splash_window && !show_message_window)
	{
		ImVec2 fps_window_pos(5, 5);
		ImVec2 fps_window_size(200, 0);

		// Get last calculated window size (because of 'ImGuiWindowFlags_AlwaysAutoResize')
		ImGuiWindow *const fps_window = ImGui::FindWindowByName("OSD");
		if (fps_window != nullptr)
		{
			fps_window_size  = fps_window->Size;
			const int osd_lines = _sherbet_osd_horizontal
				? ((show_clock || show_fps || show_frametime || show_preset_name) ? 1 : 0)
				: ((show_clock ? 1 : 0) + (show_fps ? 1 : 0) + (show_frametime ? 1 : 0) + (show_preset_name ? 1 : 0));
			fps_window_size.y = std::max(fps_window_size.y, _imgui_context->Style.FramePadding.y * 4.0f + _imgui_context->Style.ItemSpacing.y +
				(_imgui_context->Style.ItemSpacing.y + _imgui_context->Style.FontSizeBase * _fps_scale) * osd_lines);
		}

		// SHERBET: 자유 X/Y 배치 (화면 비율)
		fps_window_pos.x = _sherbet_osd_x * ImMax(0.0f, imgui_io.DisplaySize.x - fps_window_size.x);
		fps_window_pos.y = _sherbet_osd_y * ImMax(0.0f, imgui_io.DisplaySize.y - fps_window_size.y);
		const bool osd_align_right = _sherbet_osd_x > 0.5f;

		ImGuiWindowFlags osd_flags =
			ImGuiWindowFlags_NoDecoration |
			ImGuiWindowFlags_NoNav |
			ImGuiWindowFlags_NoSavedSettings |
			ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_NoFocusOnAppearing |
			ImGuiWindowFlags_NoBackground |
			ImGuiWindowFlags_AlwaysAutoResize;
		if (!_show_overlay)
			osd_flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
		// SHERBET: 위치는 **사용자가 OSD 를 끌고 있을 때만** 창에서 읽어 저장하고, 그 밖엔 항상
		// 저장값으로 놓는다. 예전엔 메뉴가 열리면 창 위치를 매 프레임 비율로 되돌려 저장했는데,
		// 배치(추정 높이)와 저장(실제 높이)의 크기가 달라 Home 을 누를 때마다 위로 기어 올라갔다.
		// 크기를 맞춰도 apply_style() 이 첫 메뉴 열림에야 패딩을 바꿔 세션마다 조금씩 밀린다 —
		// 끌지 않은 프레임엔 저장 자체를 안 하는 게 유일하게 드리프트가 없는 방법이다.
		const bool osd_dragging = _show_overlay && fps_window != nullptr && _imgui_context->MovingWindow == fps_window;
		if (!osd_dragging)
			ImGui::SetNextWindowPos(fps_window_pos);
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(_fps_col[0], _fps_col[1], _fps_col[2], _fps_col[3]));
		ImGui::Begin("OSD", nullptr, osd_flags);

		ImGui::PushFont(nullptr, _imgui_context->Style.FontSizeBase * _fps_scale);

		const float content_width = ImGui::GetContentRegionAvail().x;
		char temp[32];

		// SHERBET: 가로 배치 옵션 — 켜면 항목을 " | " 로 이어 한 줄로, 끄면 기존처럼 세로로 쌓는다.
		std::string osd_row; // 가로 모드 누적 버퍼
		auto osd_emit = [&](const char *text, int len) {
			if (_sherbet_osd_horizontal)
			{
				if (!osd_row.empty()) osd_row += "  |  ";
				osd_row.append(text, len);
			}
			else
			{
				if (osd_align_right) // Align text to the right of the window(세로 모드만)
					ImGui::SetCursorPosX(content_width - ImGui::CalcTextSize(text, text + len).x + _imgui_context->Style.ItemSpacing.x);
				ImGui::TextUnformatted(text, text + len);
			}
		};

		if (show_clock)
		{
			const std::time_t t = std::chrono::system_clock::to_time_t(_current_time);
			struct tm tm; localtime_s(&tm, &t);

			int temp_size;
			switch (_clock_format)
			{
			default:
			case 0:
				temp_size = ImFormatString(temp, IM_ARRAYSIZE(temp), "%02d:%02d", tm.tm_hour, tm.tm_min);
				break;
			case 1:
				temp_size = ImFormatString(temp, IM_ARRAYSIZE(temp), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
				break;
			case 2:
				temp_size = ImFormatString(temp, IM_ARRAYSIZE(temp), "%.4d-%.2d-%.2d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
				break;
			}
			osd_emit(temp, temp_size);
		}
		if (show_fps)
		{
			const int temp_size = ImFormatString(temp, IM_ARRAYSIZE(temp), "%.0f fps", imgui_io.Framerate);
			osd_emit(temp, temp_size);
		}
		if (show_frametime)
		{
			const int temp_size = ImFormatString(temp, IM_ARRAYSIZE(temp), "%5.2f ms", 1000.0f / imgui_io.Framerate);
			osd_emit(temp, temp_size);
		}
		if (show_preset_name)
		{
			const std::string preset_name = _current_preset_path.stem().u8string();
			osd_emit(preset_name.c_str(), static_cast<int>(preset_name.size()));
		}

		// 가로 모드: 누적한 한 줄을 그린다(오른쪽 정렬 지원)
		if (_sherbet_osd_horizontal && !osd_row.empty())
		{
			if (osd_align_right)
				ImGui::SetCursorPosX(content_width - ImGui::CalcTextSize(osd_row.c_str(), osd_row.c_str() + osd_row.size()).x + _imgui_context->Style.ItemSpacing.x);
			ImGui::TextUnformatted(osd_row.c_str(), osd_row.c_str() + osd_row.size());
		}

		ImGui::Dummy(ImVec2(200, 0)); // Force a minimum window width

		ImGui::PopFont();

		if (osd_dragging)
		{
			// ⚠️ 비율로 되돌릴 때도 **배치에 쓴 fps_window_size** 로 나눈다. 실제 창 크기(GetWindowSize)로
			//    나누면 배치 쪽 추정 높이(13px 큼)와 어긋나 놓는 순간 튄다.
			const ImVec2 wp = ImGui::GetWindowPos();
			const ImVec2 ws = fps_window_size;
			const float nx = (imgui_io.DisplaySize.x - ws.x) > 1.0f ? wp.x / (imgui_io.DisplaySize.x - ws.x) : 0.0f;
			const float ny = (imgui_io.DisplaySize.y - ws.y) > 1.0f ? wp.y / (imgui_io.DisplaySize.y - ws.y) : 0.0f;
			const float cnx = ImClamp(nx, 0.0f, 1.0f);
			const float cny = ImClamp(ny, 0.0f, 1.0f);
			if (fabsf(cnx - _sherbet_osd_x) > 0.001f || fabsf(cny - _sherbet_osd_y) > 0.001f)
			{
				_sherbet_osd_x = cnx;
				_sherbet_osd_y = cny;
				save_config();
			}
		}

		ImGui::End();
		ImGui::PopStyleColor();
	}

	// ⚠️ 영역을 잡는 동안에는 Sherbet 창을 그리지 않는다. HUD 는 게임 화면에 있으므로
	//    창이 그 위를 덮으면 무엇을 잡는지 볼 수 없다. 창이 없으면 IO.WantCaptureMouse 가
	//    false 라 드래그가 그대로 들어오고, _show_overlay 는 여전히 true 라 게임 입력은
	//    계속 막힌다(오발 없음). 나가는 길은 우클릭/Esc 이며 안내를 화면에 띄운다.
	// SHERBET: 사이드공지 단축키로 연 오버레이는 큰 메뉴 대신 작은 창 하나만 그린다.
	// 오버레이는 그대로 열려 있어서 게임 입력 막기·마우스 커서·Esc 가 큰 메뉴 때와 똑같이 동작한다.
	// 귓속말 버튼 자리를 잡는 동안에도 같은 이유로 큰 메뉴를 숨긴다(버튼이 메뉴 밑에 있을 수 있다).
	if (_show_overlay && !_sherbet_mag_picking && !_sherbet_ime_whisper_placing && _sherbet_side_quick)
	{
		sherbet::apply_style(_imgui_context->Style, sherbet::active_theme());
		sherbet_draw_side_quick();
	}
	else if ((_show_overlay || sherbet_ghost) && !_sherbet_mag_picking && !_sherbet_ime_whisper_placing)
	{
		const ImGuiViewport *const viewport = ImGui::GetMainViewport();
		if (sherbet_ghost)
		{
			ImGui::ClearActiveID(); // 치던 입력칸이 닫힌 뒤에도 키를 잡고 있지 않게
			if (_imgui_context->OpenPopupStack.Size > 0)
				ImGui::ClosePopupToLevel(0, false); // 열려 있던 목록·대화창은 같이 흐려지지 않으니 바로 닫는다
		}

		sherbet::apply_style(_imgui_context->Style, sherbet::active_theme());

		// Change font size if user presses the control key and moves the mouse wheel
		if (!_no_font_scaling && !sherbet_ghost && imgui_io.KeyCtrl && imgui_io.MouseWheel != 0 && ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow))
		{
			_imgui_context->Style.FontScaleMain = ImClamp(_imgui_context->Style.FontScaleMain + imgui_io.MouseWheel * 0.25f, 0.5f, 4.0f);
			save_config();

			_is_font_scaling = true;
		}

		if (_is_font_scaling)
		{
			if (!imgui_io.KeyCtrl)
				_is_font_scaling = false;

			ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, _imgui_context->Style.WindowPadding * 2.0f);
			ImGui::Begin("FontScaling", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
			ImGui::Text(_("Scaling font size (%d) with 'Ctrl' + mouse wheel"), static_cast<int>(_imgui_context->Style.FontSizeBase * _imgui_context->Style.FontScaleMain));
			ImGui::End();
			ImGui::PopStyleVar();
		}

		// SHERBET: 아담한 플로팅 오버레이 창 — 전체화면이 아니라 게임 위에 뜨는 카드형 창.
		// 이동/크기조절 가능하며, 옮긴 위치·크기는 ImGui 설정으로 유지된다.
		// 기본/최소 높이를 넉넉히 — 리쉐이드 원본 홈의 하단바(다시 로드/성능 모드)가
		// 낮은 창에서 화면 밖으로 밀려 잘리던 문제(사용자 피드백) 방지
		const ImVec2 sherbet_win_size(770.0f, ImClamp(viewport->Size.y * 0.84f, 560.0f, 900.0f));
		ImGui::SetNextWindowPos(
			viewport->Pos + ImVec2((viewport->Size.x - sherbet_win_size.x) * 0.5f, viewport->Size.y * 0.07f),
			ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSize(sherbet_win_size, ImGuiCond_FirstUseEver);
		// 최소 높이도 하단바가 항상 보이도록 상향(단, 화면보다 크게는 안 되게 max=viewport)
		ImGui::SetNextWindowSizeConstraints(ImVec2(540.0f, ImMin(560.0f, viewport->Size.y)), viewport->Size);
		// 열릴 때 창이 툭 튀어나오지 않는다: 살짝 작고 아래에서 커지며 떠오르고(0.2초), 둘레에 강조색 빛이 한 번 번진다(0.5초).
		// 지난 프레임에 안 그렸으면 처음부터. 닫힌 뒤 사라지는 중(ghost)에는 시간이 흐르지 않는다.
		static int s_sherbet_open_frame = -2;
		static float s_sherbet_open_t = 1.0f, s_sherbet_glow_t = 1.0f;
		if (!sherbet_ghost)
		{
			if (ImGui::GetFrameCount() != s_sherbet_open_frame + 1)
				s_sherbet_open_t = s_sherbet_glow_t = 0.0f;
			s_sherbet_open_frame = ImGui::GetFrameCount();
			s_sherbet_open_t = ImMin(1.0f, s_sherbet_open_t + _imgui_context->IO.DeltaTime / 0.20f);
			s_sherbet_glow_t = ImMin(1.0f, s_sherbet_glow_t + _imgui_context->IO.DeltaTime / 0.50f);
		}
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
		ImGui::Begin("Sherbet###Viewport", nullptr,
			ImGuiWindowFlags_NoTitleBar |
			ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_NoScrollbar |
			ImGuiWindowFlags_NoFocusOnAppearing |
			ImGuiWindowFlags_NoBackground |
			(sherbet_ghost ? ImGuiWindowFlags_NoInputs : 0));
		ImGui::PopStyleVar();
		ImGuiWindow *const sherbet_root_window = ImGui::GetCurrentWindow();

		{
			// 애니메이션 배경 + 파티클 — '창 영역'에만 그린다(게임은 창 밖에서 그대로 보임)
			// 창 전체가 항상 화면 안에 있도록 위치를 매 프레임 보정.
			// (예전 전체화면 빌드가 imgui.ini 에 남긴 큰 창 크기/아래로 치우친 위치 때문에
			//  창 하단이 화면 밖으로 밀려 하단바(다시 로드/성능 모드)가 잘리던 문제 방지)
			const ImVec2 sherbet_wpos = ImGui::GetWindowPos();
			const ImVec2 sherbet_wsize = ImGui::GetWindowSize();
			const ImVec2 sherbet_clamped(
				ImClamp(sherbet_wpos.x, viewport->Pos.x, viewport->Pos.x + ImMax(0.0f, viewport->Size.x - sherbet_wsize.x)),
				ImClamp(sherbet_wpos.y, viewport->Pos.y, viewport->Pos.y + ImMax(0.0f, viewport->Size.y - sherbet_wsize.y)));
			if (sherbet_clamped.x != sherbet_wpos.x || sherbet_clamped.y != sherbet_wpos.y)
				ImGui::SetWindowPos(sherbet_clamped);

			ImDrawList *const sherbet_bg = ImGui::GetWindowDrawList();
			const ImVec2 sherbet_vmin = ImGui::GetWindowPos();
			const ImVec2 sherbet_vmax = ImVec2(sherbet_vmin.x + ImGui::GetWindowSize().x, sherbet_vmin.y + ImGui::GetWindowSize().y);
			static float s_sherbet_time = 0.0f; s_sherbet_time += _imgui_context->IO.DeltaTime;
			// SHERBET: 배경 보기 탭에 있는데 기능이 꺼졌으면(잠금 화면 미리보기 포함) 홈으로 — 배경을 그리기 전에 정한다.
			_sherbet_tab = sherbet::bgview::resolve_tab(_sherbet_tab, sherbet_feature_unlocked("custompicture"), _sherbet_bg_on);
			const bool sherbet_bgview_tab = _sherbet_tab == sherbet::bgview::kTab;
			// SHERBET: custompicture 기능 구매자 — 켜져 있고 이미지가 로딩됐으면 그라디언트 대신 사진 배경 + 가독성 스크림
			_sherbet_bg_draw[0] = sherbet_vmax.x - sherbet_vmin.x; // GIF 를 풀 크기 = 실제로 그려지는 크기(지금 창)
			_sherbet_bg_draw[1] = sherbet_vmax.y - sherbet_vmin.y;
			if (_sherbet_bg_dirty)
				sherbet_load_background();
			if (_sherbet_bg_on && sherbet_feature_unlocked("custompicture"))
				sherbet_bg_anim_tick(); // GIF 배경: 여기(메뉴를 그릴 때)서만 흐르고 올린다
			// 판정은 sherbet_feature_unlocked 로 한다 — has_feature 만 보면 「잠금 화면
			// 미리보기」를 켜도 배경은 계속 그려져서, 판매자가 잠긴 화면을 확인할 수 없다.
			// (잠긴 기능은 UI 뿐 아니라 일도 돌면 안 된다 — sherbet_paid.hpp 규약.)
			const bool sherbet_photo_bg = _sherbet_bg_on && sherbet_feature_unlocked("custompicture") && _sherbet_bg_srv != 0 && _sherbet_bg_w > 0;
			if (sherbet_photo_bg)
			{
				// 창을 덮도록 커버-핏(비율 유지, 넘치는 부분은 잘라냄) UV 계산
				const float win_w = sherbet_vmax.x - sherbet_vmin.x, win_h = sherbet_vmax.y - sherbet_vmin.y;
				const float img_ar = static_cast<float>(_sherbet_bg_w) / static_cast<float>(_sherbet_bg_h);
				const float win_ar = win_h > 0.0f ? win_w / win_h : 1.0f;
				ImVec2 uv0(0, 0), uv1(1, 1);
				if (img_ar > win_ar) { const float u = win_ar / img_ar; uv0.x = 0.5f - u * 0.5f; uv1.x = 0.5f + u * 0.5f; }
				else                 { const float v = img_ar / win_ar; uv0.y = 0.5f - v * 0.5f; uv1.y = 0.5f + v * 0.5f; }
				// 배경 보기 탭은 그림 그대로 — 투명도·어둡게 설정을 무시한다(카드가 없으니 가독성 스크림이 필요 없다).
				const float op = sherbet_bgview_tab ? 1.0f : ImClamp(_sherbet_bg_opacity, 0.0f, 1.0f);
				sherbet_bg->AddImageRounded(_sherbet_bg_srv.handle, sherbet_vmin, sherbet_vmax, uv0, uv1, IM_COL32(255, 255, 255, static_cast<int>(op * 255.0f)), 12.0f);
				const int dim = sherbet_bgview_tab ? 0 : static_cast<int>(ImClamp(_sherbet_bg_dim, 0.0f, 1.0f) * 255.0f);
				if (dim > 0)
					sherbet_bg->AddRectFilled(sherbet_vmin, sherbet_vmax, IM_COL32(0, 0, 0, dim), 12.0f);
			}
			else
			{
				sherbet::draw_background(sherbet_bg, sherbet_vmin, sherbet_vmax, sherbet::active_theme(), s_sherbet_time, 12.0f);
			}
			if (!(sherbet_bgview_tab && sherbet_photo_bg)) // 배경 보기 는 그림만 — 테마 파티클을 얹지 않는다
				sherbet::draw_particles(sherbet_bg, sherbet_vmin, sherbet_vmax, sherbet::active_theme(), s_sherbet_time);
			// 얇은 테두리(카드 느낌)
			sherbet_bg->AddRect(sherbet_vmin, sherbet_vmax, sherbet::active_theme().border, 12.0f, 0, 1.5f);
			if (s_sherbet_glow_t < 1.0f && !sherbet_ghost)
			{
				// 창이 나타나는 만큼 켜졌다가 서서히 꺼진다. 창 밖으로 번져야 해서 배경 그리기 목록에 그린다.
				const float glow = ImMin(1.0f, s_sherbet_open_t * 1.5f) * (1.0f - s_sherbet_glow_t) * (1.0f - s_sherbet_glow_t);
				ImDrawList *const glow_dl = ImGui::GetBackgroundDrawList();
				for (int i = 1; i <= 6; ++i)
					glow_dl->AddRect(
						ImVec2(sherbet_vmin.x - i * 3.0f, sherbet_vmin.y - i * 3.0f), ImVec2(sherbet_vmax.x + i * 3.0f, sherbet_vmax.y + i * 3.0f),
						sherbet::with_alpha(sherbet::active_theme().accent, static_cast<ImU32>(90.0f * glow * (1.0f - i / 7.0f))), 12.0f + i * 3.0f, 0, 3.0f);
			}
		}

		// SHERBET: 온라인 인증 — 미인증이면 로그인 패널만 노출(효과/오버레이 잠금)
		_sherbet_auth.tick();
		// 콘텐츠 페치 완료 엣지 감지(진행중→끝) → "불러오기 완료" 배너 3초 표시
		{
			const bool active_now = _sherbet_auth.content_active();
			if (_sherbet_content_was_active && !active_now)
				_sherbet_content_done_timer = 3.0f;
			_sherbet_content_was_active = active_now;
			if (_sherbet_content_done_timer > 0.0f)
				_sherbet_content_done_timer -= _imgui_context->IO.DeltaTime;
		}
		// SHERBET: 자동 내 전용 불러오기(티켓 A15 — 버튼을 몰라 프리셋·이펙트 없이 문의). 판정은 sherbet_nudge.hpp.
		// 메뉴를 그리는 이 자리에 둔다 — 받은 뒤 효과 다시 읽기(take_files_changed)와 "불러오기 완료" 배너가 여기 있다.
		// 로그인한 계정마다 한 번 시도하고 곧바로 설정에 남긴다 — 실패해도 다시 돌지 않는다.
		if (sherbet::auth::enabled() && _sherbet_auth.is_authed())
		{
			const std::string af_account = _sherbet_auth.account_id();
			if (af_account != _sherbet_autofetch_seen)
			{
				_sherbet_autofetch_seen = af_account;
				bool af_have_cache = false;
				const size_t af_missing = _sherbet_auth.count_missing_content(af_have_cache);
				if (sherbet::nudge::should_autofetch(true, true, af_account, _sherbet_autofetch_done, af_have_cache, af_missing, _sherbet_auth.content_active()))
				{
					_sherbet_autofetch_done = sherbet::nudge::add_id(_sherbet_autofetch_done, af_account);
					save_config();
					_sherbet_auth.begin_fetch_content();
				}
			}
		}
		// (/content/me 반영은 draw_gui 맨 위 — early-out 위 — 로 옮겼다. 메뉴를 안 열어도 산 기능이 열려야 한다.)
		if (_sherbet_auth.take_files_changed())
		{
			const std::filesystem::path fx_dir = _config_path.parent_path() / L"Sherbet-Fx";
			bool added = false;
			if (std::find(_effect_search_paths.begin(), _effect_search_paths.end(), fx_dir) == _effect_search_paths.end())
			{ _effect_search_paths.push_back(fx_dir); added = true; }
			if (std::find(_texture_search_paths.begin(), _texture_search_paths.end(), fx_dir) == _texture_search_paths.end())
			{ _texture_search_paths.push_back(fx_dir); added = true; }
			if (added) save_config();
			reload_effects();
		}
		// SHERBET: 자동 롤백 직후 세션(스펙 §5.4 R11) — 매핑된 이미지가 마커가 비난하는
		// 그 바이너리라 update_effects 가 조기 반환한다. 그러면 오버레이가 평소처럼 보이는데
		// 효과만 안 걸리는 상태가 되므로, 정상 UI 대신 **무슨 일이 있었는지**만 설명한다.
		// ⚠️ 이 상태에서도 오버레이는 그린다. DllMain 에서 `return FALSE` 로 막으면
		//    dxgi 프록시 export 가 사라져 게임 자체가 안 켜진다.
		if (sherbet::update::safe_mode())
		{
			ImGui::SetCursorPos(ImVec2(16.0f, 9.0f));
			ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.5f);
			ImGui::TextUnformatted("Sherbet");
			ImGui::PopFont();

			const float avail_w = ImGui::GetContentRegionAvail().x;
			ImGui::Dummy(ImVec2(0, ImGui::GetContentRegionAvail().y * 0.24f));
			auto centered_text = [avail_w](const char *text) {
				const float tw = ImGui::CalcTextSize(text).x;
				ImGui::SetCursorPosX((avail_w - tw) * 0.5f);
				ImGui::TextUnformatted(text);
			};

			ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.4f);
			centered_text(ICON_FK_UNDO "  \xEC\x9D\xB4\xEC\xA0\x84 \xEB\xB2\x84\xEC\xA0\x84\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x90\x98\xEB\x8F\x8C\xEB\xA0\xB8\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4"); // "이전 버전으로 되돌렸습니다"
			ImGui::PopFont();
			ImGui::Spacing();

			// 어떤 버전이 실패했는지는 마커가 알고 있다(state 와 무관하게 읽힌다).
			const std::string bad = sherbet::update::rolled_back_version();
			if (!bad.empty())
			{
				char line[160];
				std::snprintf(line, sizeof(line),
					"v%s \xEC\x97\x85\xEB\x8D\xB0\xEC\x9D\xB4\xED\x8A\xB8\xEA\xB0\x80 \xEC\x8B\xA4\xED\x8C\xA8\xED\x95\xB4\xEC\x84\x9C \xEC\x9D\xB4\xEC\xA0\x84 \xEB\xB2\x84\xEC\xA0\x84\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x90\x98\xEB\x8F\x8C\xEB\xA0\xB8\xEC\x96\xB4\xEC\x9A\x94.", bad.c_str()); // "v… 업데이트가 실패해서 이전 버전으로 되돌렸어요."
				centered_text(line);
			}
			centered_text("\xEC\x9D\xB4\xEB\xB2\x88 \xED\x8C\x90\xEC\x97\x90\xEB\x8A\x94 \xED\x9A\xA8\xEA\xB3\xBC\xEA\xB0\x80 \xEA\xBA\xBC\xEC\xA0\xB8 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94. \xEA\xB2\x8C\xEC\x9E\x84\xEC\x9D\x84 \xEA\xBB\x90\xEB\x8B\xA4 \xEC\xBC\x9C\xEB\xA9\xB4 \xEC\xA0\x95\xEC\x83\x81\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x8F\x8C\xEC\x95\x84\xEC\x98\xB5\xEB\x8B\x88\xEB\x8B\xA4."); // "이번 판에는 효과가 꺼져 있어요. 게임을 껐다 켜면 정상으로 돌아옵니다."

			ImGui::Spacing();
			ImGui::Spacing();
			// 복구 수단([그래도 다시 시도] · 새 버전이 있으면 [업데이트])
			draw_sherbet_update_card(false);

			ImGui::End();
		}
		else
		if (sherbet::auth::enabled() && !_sherbet_auth.is_authed())
		{
			ImGui::SetCursorPos(ImVec2(16.0f, 9.0f));
			ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.5f);
			ImGui::TextUnformatted("Sherbet");
			ImGui::PopFont();

			const float avail_w = ImGui::GetContentRegionAvail().x;
			ImGui::Dummy(ImVec2(0, ImGui::GetContentRegionAvail().y * 0.30f));
			auto centered_text = [avail_w](const char *text) {
				const float tw = ImGui::CalcTextSize(text).x;
				ImGui::SetCursorPosX((avail_w - tw) * 0.5f);
				ImGui::TextUnformatted(text);
			};

			ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.4f);
			centered_text(ICON_FK_LOCK "  \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8\xEC\x9D\xB4 \xED\x95\x84\xEC\x9A\x94\xED\x95\xA9\xEB\x8B\x88\xEB\x8B\xA4"); // "로그인이 필요합니다"
			ImGui::PopFont();
			ImGui::Spacing();

			// 로그인 버튼(진행 중이면 비활성 + 스피너 대신 텍스트)
			const bool busy = _sherbet_auth.login_active();
			const char *btn = ICON_FK_COMMENTS "  \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C\xEB\xA1\x9C \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8"; // "디스코드로 로그인"
			const float bw = ImGui::CalcTextSize(btn).x + 40.0f;
			ImGui::SetCursorPosX((avail_w - bw) * 0.5f);
			ImGui::BeginDisabled(busy);
			if (ImGui::Button(btn, ImVec2(bw, 0.0f)))
				_sherbet_auth.begin_login();
			ImGui::EndDisabled();

			// 상태 텍스트(대기중/거부 사유/실패) — status_text()는 락 안에서 복사한 std::string 값 반환
			const std::string st = _sherbet_auth.status_text();
			if (!st.empty()) { ImGui::Spacing(); centered_text(st.c_str()); }

			// SHERBET: 다른 디스코드 계정으로 로그인한 경우를 스스로 알아보게(티켓 A9). 토큰에 남은 이름이 있으면
			// (역할이 빠져 verify 가 거절한 경우) 그 계정을 말해 주고, 역할 거절 직후면 브라우저 계정을 확인하라고 한다.
			// 서버는 거절할 때 이름을 안 보내므로 그 경우엔 이름 없이 안내만 한다.
			if (const std::string last_acc = _sherbet_auth.account_name(); !last_acc.empty() && !busy)
			{
				char acc_line[320];
				std::snprintf(acc_line, sizeof(acc_line), "\xEC\xA7\x80\xEB\x82\x9C\xEB\xB2\x88\xEC\x97\x90\xEB\x8A\x94 %s \xEA\xB3\x84\xEC\xA0\x95\xEC\x9C\xBC\xEB\xA1\x9C \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94.", last_acc.c_str()); // "지난번에는 %s 계정으로 로그인했어요."
				ImGui::Spacing();
				ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
				centered_text(acc_line);
				centered_text("\xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x9C \xEA\xB3\x84\xEC\xA0\x95\xEC\x9D\xB4 \xEC\x95\x84\xEB\x8B\x88\xEB\xA9\xB4 \xEC\x9C\x84 \xEB\xB2\x84\xED\x8A\xBC\xEC\x9C\xBC\xEB\xA1\x9C \xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x9C \xEA\xB3\x84\xEC\xA0\x95\xEC\x97\x90 \xEB\x8B\xA4\xEC\x8B\x9C \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8\xED\x95\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"); // "구매한 계정이 아니면 위 버튼으로 구매한 계정에 다시 로그인해 주세요"
				ImGui::PopStyleColor();
			}
			else if (st == "\xEA\xB5\xAC\xEB\xA7\xA4\xEC\x9E\x90 \xEC\x97\xAD\xED\x95\xA0\xEC\x9D\xB4 \xEC\x97\x86\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4") // "구매자 역할이 없습니다"(sherbet_auth.cpp 의 거절 문구)
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
				centered_text("\xEB\xB8\x8C\xEB\x9D\xBC\xEC\x9A\xB0\xEC\xA0\x80\xEC\x97\x90 \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8\xEB\x90\x9C \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEA\xB3\x84\xEC\xA0\x95\xEC\x9D\xB4 \xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x9C \xEA\xB3\x84\xEC\xA0\x95\xEC\x9D\xB8\xEC\xA7\x80 \xED\x99\x95\xEC\x9D\xB8\xED\x95\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"); // "브라우저에 로그인된 디스코드 계정이 구매한 계정인지 확인해 주세요"
				ImGui::PopStyleColor();
			}

			ImGui::Spacing();
			centered_text("\xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8 \xED\x9B\x84 \xEC\x9E\x90\xEB\x8F\x99\xEC\x9C\xBC\xEB\xA1\x9C \xEC\xA7\x84\xED\x96\x89\xEB\x90\xA9\xEB\x8B\x88\xEB\x8B\xA4"); // "로그인 후 자동으로 진행됩니다"

			// (b) 인증 게이트 패널 안 — ★ **로그인이 깨진 빌드를 구제하는 유일한 경로다.**
			// 매니페스트 엔드포인트가 미인증이라 여기서도 업데이트가 실제로 동작한다.
			ImGui::Spacing();
			ImGui::Spacing();
			draw_sherbet_update_card(false);

			ImGui::End();
		}
		else
		// SHERBET: 노드락 — 등록되지 않은 PC면 오버레이 콘텐츠 대신 안내문만 표시
		// (헤더의 원클릭 버튼도 인증 통과 후에만 그려져, 미승인 PC에서 기능이 눌리지 않음)
		if (!sherbet::nodelock::is_authorized(_config_path.parent_path().u8string()))
		{
			ImGui::SetCursorPos(ImVec2(16.0f, 9.0f));
			ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.5f);
			ImGui::TextUnformatted("Sherbet");
			ImGui::PopFont();
			const float avail_w = ImGui::GetContentRegionAvail().x;
			ImGui::Dummy(ImVec2(0, ImGui::GetContentRegionAvail().y * 0.32f));
			auto centered = [avail_w](const char *text) {
				const float tw = ImGui::CalcTextSize(text).x;
				ImGui::SetCursorPosX((avail_w - tw) * 0.5f);
				ImGui::TextUnformatted(text);
			};
			ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.5f);
			centered(ICON_FK_LOCK "  \xEC\x9D\xB4 \xEB\xB9\x8C\xEB\x93\x9C\xEB\x8A\x94 \xEB\x8B\xA4\xEB\xA5\xB8 PC\xEC\x97\x90 \xEB\x93\xB1\xEB\xA1\x9D\xEB\x90\x98\xEC\x96\xB4 \xEC\x9E\x88\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4"); // "이 빌드는 다른 PC에 등록되어 있습니다"
			ImGui::PopFont();
			ImGui::Spacing();
			centered("\xEC\xB2\x98\xEC\x9D\x8C \xEC\x8B\xA4\xED\x96\x89\xED\x95\x9C PC\xEC\x97\x90\xEC\x84\x9C\xEB\xA7\x8C \xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEA\xB0\x80 \xEC\x97\xB4\xEB\xA6\xBD\xEB\x8B\x88\xEB\x8B\xA4"); // "처음 실행한 PC에서만 오버레이가 열립니다"
			centered("PC \xEB\xB3\x80\xEA\xB2\xBD/\xEC\x9E\xAC\xEC\x84\xA4\xEC\xB9\x98\xEB\x8A\x94 \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C\xEB\xA1\x9C \xEB\xAC\xB8\xEC\x9D\x98\xED\x95\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"); // "PC 변경/재설치는 디스코드로 문의해 주세요"
			ImGui::Spacing();
			const char *btn = ICON_FK_COMMENTS "  \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEB\xAC\xB8\xEC\x9D\x98"; // "디스코드 문의"
			ImGui::SetCursorPosX((avail_w - ImGui::CalcTextSize(btn).x) * 0.5f);
			ImGui::TextLinkOpenURL(btn, SHERBET_DISCORD_URL);
			ImGui::End();
		}
		else
		{
		// 상단 헤더 = 브랜드 + 원클릭 버튼(스샷·성능·리로드) + 드래그 핸들(빈 공간을 끌면 창 이동)
		{
			ImGui::SetCursorPos(ImVec2(16.0f, 9.0f));
			ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.5f);
			const float sherbet_title_h = ImGui::GetFontSize(); // 실제 렌더 크기(FontScaleMain 반영)
			ImGui::TextUnformatted("Sherbet");
			ImGui::PopFont();
			ImGui::SameLine(0.0f, 8.0f);
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("%s", sherbet::active_theme().display_name);

			// 폰트 확대(Ctrl+휠)에도 겹치지 않게 헤더 높이/버튼 크기를 폰트 기준으로 계산
			const float sherbet_header_h = ImMax(sherbet::header_height, sherbet_title_h + 18.0f);
			// 우측 원클릭 버튼 3종 (기존 기능 호출만)
			const float bh = ImGui::GetFrameHeight() * 0.9f, bw = bh * 1.4f, gap = 6.0f;
			const float win_w = ImGui::GetWindowSize().x;
			const float buttons_left = win_w - 14.0f - (bw * 4.0f + gap * 3.0f);

			// SHERBET: 구매자 각인 — 테마 이름 오른쪽. 스플래시·정보 탭과 **같은 이름**을 쓴다
			// (서버가 릴레이한 디스코드 표시이름 우선 → SHERBET_OWNER 폴백 → 빈 문자열).
			if (const std::string hdr_owner = sherbet::auth::effective_owner_name(_sherbet_auth); !hdr_owner.empty())
			{
				// ⚠️ 오른쪽 원클릭 버튼 4개를 침범하면 안 된다. 남는 폭을 재서 긴 문구가 안 들어가면
				//    짧은 문구로, 그것도 안 들어가면 **아예 그리지 않는다** — 반쯤 잘린 각인은
				//    각인이 아니라 버그로 보인다("Sherbet" 이 "bet" 으로 보이던 그 건과 같은 실수).
				//    폰트 크기는 사용자가 바꿀 수 있으므로 고정 픽셀로 재지 않고 매번 잰다.
				ImGui::SameLine(0.0f, 8.0f);
				const float room = buttons_left - ImGui::GetCursorPosX() - 8.0f;
				const std::string mark_full = "\xC2\xB7 " + hdr_owner + " \xEC\xA0\x84\xEC\x9A\xA9 \xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80 \xEB\xA6\xAC\xEC\x89\x90\xEC\x9D\xB4\xEB\x93\x9C"; // "· <이름> 전용 커스텀 리쉐이드"
				const std::string mark_short = "\xC2\xB7 " + hdr_owner + " \xEC\xA0\x84\xEC\x9A\xA9 \xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80"; // "· <이름> 전용 커스텀"
				if (ImGui::CalcTextSize(mark_full.c_str()).x <= room)
					ImGui::TextDisabled("%s", mark_full.c_str());
				else if (ImGui::CalcTextSize(mark_short.c_str()).x <= room)
					ImGui::TextDisabled("%s", mark_short.c_str());
				// 자리가 없으면 그리지 않는다. 바로 아래 SetCursorPos 가 커서를 절대좌표로 옮기므로
				// 여기서 줄을 정리해 줄 필요는 없다.
			}

			ImGui::SetCursorPos(ImVec2(buttons_left, (sherbet_header_h - bh) * 0.5f));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 999.0f);
			ImGui::PushStyleColor(ImGuiCol_Button, ImGui::ColorConvertU32ToFloat4(sherbet::active_theme().chip));
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(sherbet::active_theme().text));
			// 반반 비교 토글 — 켜져 있으면 액센트 색으로 강조
			const bool cmp_on = _sherbet_compare_active;
			if (cmp_on)
				ImGui::PushStyleColor(ImGuiCol_Button, ImGui::ColorConvertU32ToFloat4(sherbet::active_theme().accent));
			if (ImGui::Button(ICON_FK_ADJUST "##sherbet_compare", ImVec2(bw, bh)))
				_sherbet_compare_active = !_sherbet_compare_active;
			if (cmp_on)
				ImGui::PopStyleColor();
			ImGui::SetItemTooltip("\xEB\xB0\x98\xEB\xB0\x98 \xEB\xB9\x84\xEA\xB5\x90(\xEC\xA0\x81\xEC\x9A\xA9 \xEC\xA0\x84/\xED\x9B\x84)"); // "반반 비교(적용 전/후)"
			ImGui::SameLine(0.0f, gap);
			if (ImGui::Button(ICON_FK_CAMERA "##sherbet_shot", ImVec2(bw, bh)))
				save_screenshot(nullptr);
			ImGui::SetItemTooltip("\xEC\x8A\xA4\xED\x81\xAC\xEB\xA6\xB0\xEC\x83\xB7"); // "스크린샷"
			ImGui::SameLine(0.0f, gap);
			ImGui::BeginDisabled(is_loading());
			if (ImGui::Button(ICON_FK_BOLT "##sherbet_perf", ImVec2(bw, bh)))
			{ _performance_mode = !_performance_mode; save_config(); reload_effects(); }
			ImGui::SetItemTooltip("\xEC\x84\xB1\xEB\x8A\xA5 \xEB\xAA\xA8\xEB\x93\x9C"); // "성능 모드"
			ImGui::SameLine(0.0f, gap);
			if (ImGui::Button(ICON_FK_REFRESH "##sherbet_reload", ImVec2(bw, bh)))
				reload_effects();
			ImGui::SetItemTooltip("\xEB\x8B\xA4\xEC\x8B\x9C \xEB\xA1\x9C\xEB\x93\x9C"); // "다시 로드"
			ImGui::EndDisabled();
			ImGui::PopStyleColor(2);
			ImGui::PopStyleVar();

			ImGui::SetCursorPos(ImVec2(0.0f, sherbet_header_h));
		}

		// 좌측 레일
		// 레일 배경은 테마의 bg0 를 살짝 얹는다 — 검정 고정이면 라이트 테마(딸기)에서 회색 띠로 떠 보임.
		// 단, 커스텀 사진 배경이 켜져 있으면 테마색이 사진과 충돌하므로 중립적인 어두운 스크림으로 대체한다.
		const bool sherbet_rail_photo = _sherbet_bg_on && sherbet_feature_unlocked("custompicture") && _sherbet_bg_srv != 0 && _sherbet_bg_w > 0;
		const ImU32 sherbet_rail_bg = sherbet_rail_photo
			? IM_COL32(12, 12, 16, 200)                                   // 사진 위: 어떤 사진이든 어울리는 중립 다크 스크림
			: sherbet::with_alpha(sherbet::active_theme().bg0, 110);
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(sherbet_rail_bg));
		ImGui::BeginChild("##sherbet_rail", ImVec2(sherbet::rail_width, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		ImGui::PopStyleColor();
		{
			ImGui::Dummy(ImVec2(0, 8));
			// 로고 (클릭 시 홈으로 — 반응 없던 문제 해결)
			ImGui::SetCursorPosX((sherbet::rail_width - sherbet::rail_button_size) * 0.5f);
			// ⚠️ 로고는 **선택 표시를 하지 않는다**(active=false). 예전엔 홈 탭 조건을 그대로
			//    넘겨서, 오버레이를 열면 기본이 홈이라 로고와 홈 아이콘이 **둘 다** 액센트 알약 +
			//    글로우로 켜졌다 — 어느 쪽이 지금 탭인지 알 수 없는 첫 화면이었다.
			//    대신 idle_col 로 브랜드 색은 살린다(안 그러면 로고가 text_dim 으로 죽는다).
			if (sherbet::rail_button("##logo", ICON_FK_MAGIC, false, sherbet::active_theme().accent))
				_sherbet_tab = 0;
			ImGui::SetItemTooltip("Sherbet \xED\x99\x88"); // "Sherbet 홈"
			ImGui::Dummy(ImVec2(0, 10));

			struct RailItem { const char *id; const char *icon; int tab; const char *name; }; // name = 마우스를 올리면 뜨는 탭 이름
			// ⚠️ tab 번호는 config 에 저장되므로 기존 번호(0~4)를 재사용/재배치하지 않는다.
			//    새 「에임」 탭은 남는 번호 5 를 쓰고, 화면 순서만 마켓 다음으로 둔다.
			const RailItem items[] = {
				{ "##tab_home", ICON_FK_HOME, 0, "\xED\x99\x88" }, // "홈"
				{ "##tab_market", ICON_FK_SHOPPING_CART, 1, "\xEB\xA7\x88\xEC\xBC\x93" }, // "마켓"
				{ "##tab_aim", ICON_FK_CROSSHAIRS, 5, "\xEC\x97\x90\xEC\x9E\x84" }, // "에임"
				{ "##tab_aimlab", ICON_FK_BULLSEYE, 7, "\xEC\x97\x90\xEC\x9E\x84 \xEB\x9E\xA9" }, // "에임 랩"
				{ "##tab_optimize", ICON_FK_DASHBOARD, 6, "\xEC\xB5\x9C\xEC\xA0\x81\xED\x99\x94" }, // "최적화"
				{ "##tab_engine", ICON_FK_BOLT, 8, "\xEC\x97\x94\xEC\xA7\x84\xEB\xA3\xB8" }, // "엔진룸"
				{ "##tab_side", ICON_FK_COMMENTS, 9, "\xEC\x82\xAC\xEC\x9D\xB4\xEB\x93\x9C\xEA\xB3\xB5\xEC\xA7\x80" }, // "사이드공지"
				{ "##tab_bgview", ICON_FK_PICTURE, sherbet::bgview::kTab, "\xEB\xB0\xB0\xEA\xB2\xBD \xEB\xB3\xB4\xEA\xB8\xB0" }, // "배경 보기" (번호 10 — 조건부, 아래 루프에서 거른다)
				{ "##tab_settings", ICON_FK_SLIDERS, 2, "\xEC\x84\xA4\xEC\xA0\x95" }, // "설정"
				{ "##tab_about", ICON_FK_INFO_CIRCLE, 3, "\xEC\xA0\x95\xEB\xB3\xB4" }, // "정보"
				{ "##tab_addons", ICON_FK_PUZZLE_PIECE, 4, "\xEC\x95\xA0\xEB\x93\x9C\xEC\x98\xA8" }, // "애드온"
			};
			// 애드온 탭은 배열 마지막이므로 개수만 늘리면 노출된다.
			// ⚠️ 배열에 항목을 추가하면 **반드시 여기도 같이 늘린다** — 안 그러면 마지막
			//    탭이 조용히 사라진다(에임 탭 때 실제로 겪었다).
			//    에임 4→5, 최적화 5→6, 에임 랩 6→7, 엔진룸 7→8, 사이드공지 8→9, 배경 보기 9→10.
			// 배경 보기 는 애드온과 달리 배열 **가운데** 있는 조건부 탭이라 개수로 가리지 않고
			// 루프 안에서 거른다(개수로 가리면 그 뒤 탭들이 밀려 사라진다).
			int item_count = 10;
			const bool show_bgview = sherbet::bgview::rail_visible(sherbet_feature_unlocked("custompicture"), _sherbet_bg_on,
				_sherbet_bg_srv != 0 && _sherbet_bg_w > 0, _sherbet_tab == sherbet::bgview::kTab);
#if RESHADE_ADDON
			// 서드파티 애드온(REST 등)이 로드돼 있을 때만 Add-ons 탭을 노출한다 (일반 구매자에겐 숨김).
			// .addon 파일 로드분은 external=false 이지만 file 이 채워지고(REST), .asi 등 외부 등록분은 external=true.
			// 빌트인(Generic Depth 등)은 external=false + file 이 비어 있어 자연히 제외된다.
			for (const addon_info &info : addon_loaded_info)
				if (info.external || !info.file.empty()) { item_count = 11; break; }
#endif
			for (int i = 0; i < item_count; ++i)
			{
				if (items[i].tab == sherbet::bgview::kTab && !show_bgview)
					continue;
				ImGui::SetCursorPosX((sherbet::rail_width - sherbet::rail_button_size) * 0.5f);
				if (sherbet::rail_button(items[i].id, items[i].icon, _sherbet_tab == items[i].tab))
					_sherbet_tab = items[i].tab;
				ImGui::SetItemTooltip("%s", items[i].name);
				ImGui::Dummy(ImVec2(0, 4));
			}
		}
		ImGui::EndChild();

		ImGui::SameLine(0.0f, 0.0f);

		// 콘텐츠
		// ⚠️ 자식창 ID 를 탭마다 갈라 준다. 고정 문자열 하나로 두면 ImGui 가 7개 탭을 **같은 창**
		//    으로 취급해 스크롤 위치(ImGuiWindow::Scroll)와 GetStateStorage() 가 탭끼리 새어 넘어간다:
		//    설정 탭을 끝까지 내린 뒤 마켓을 열면 맨 위가 아니라 중간부터 보이고, 전환 첫 프레임엔
		//    Begin() 의 스크롤 클램프가 **직전 프레임(=이전 탭)의 ContentSize** 로 계산돼 화면이 튄다.
		//    마켓·설정은 세그먼트마다 내용 길이가 크게 달라 세그먼트까지 시드에 넣는다.
		const int sherbet_view = _sherbet_tab * 10 + (_sherbet_tab == 1 ? _sherbet_market_seg : _sherbet_tab == 2 ? _sherbet_settings_seg : 0);
		// 탭·세그먼트를 바꾸면 내용이 살짝 올라오며 나타난다(0.18초).
		static int s_sherbet_view = -1;
		static float s_sherbet_view_t = 1.0f;
		if (sherbet_view != s_sherbet_view)
		{
			s_sherbet_view = sherbet_view;
			s_sherbet_view_t = 0.0f;
		}
		s_sherbet_view_t = ImMin(1.0f, s_sherbet_view_t + _imgui_context->IO.DeltaTime / 0.18f);
		ImGui::PushID(sherbet_view);
		// 양옆·아래에 틈을 둔다 — 틈이 없어서 카드가 창 테두리에 붙고 홈의 [+] 버튼이 테두리에 잘렸다.
		// 휠은 ImGui 기본 처리(뚝뚝 끊김) 대신 smooth_scroll 이 굴린다.
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 0.0f));
		ImGui::BeginChild("##sherbet_content", ImVec2(-4.0f, -6.0f), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollWithMouse);
		ImGui::PopStyleVar();
		sherbet::smooth_scroll();
#ifdef SHERBET_UI_HARNESS
		if (s_uih.scroll_frames > 0)
		{
			s_uih.scroll_frames--;
			ImGui::SetScrollY(s_uih.scroll);
		}
		if (s_uih.trace > 0)
		{
			s_uih.trace--;
			std::ofstream(_config_path.parent_path() / L"uih_trace.txt", std::ios::app) << ImGui::GetScrollY() << ' ';
		}
#endif
		switch (_sherbet_tab)
		{
		case 0: draw_gui_home(); break;
		case 1: draw_gui_market(); break;
		case 2: draw_gui_settings(); break;
		case 3: draw_gui_about(); break;
#if RESHADE_ADDON
		case 4: draw_gui_addons(); break;
#endif
		case 5: draw_gui_aim(); break;
		case 6: draw_gui_optimize(); break;
		case 7: draw_gui_aimlab(); break;
		case 8: draw_gui_engine(); break;
		case 9: draw_gui_sidenotice(); break;
		case sherbet::bgview::kTab: draw_gui_bgview(); break;
		default: draw_gui_home(); break;
		}
		ImGuiWindow *const sherbet_content_window = ImGui::GetCurrentWindow();
		ImGui::EndChild();
		ImGui::PopID(); // ⚠️ 반드시 EndChild() 뒤 — 짝이 어긋나면 ID 스택이 다음 프레임으로 샌다
		if (s_sherbet_view_t < 1.0f)
		{
			const float k = 1.0f - s_sherbet_view_t, e = 1.0f - k * k * k;
			sherbet::fade_window(sherbet_content_window, e, (1.0f - e) * 10.0f);
		}

		ImGui::End();
		} // SHERBET: 노드락 else 블록 끝

		// 열림·닫힘 연출 — 어느 화면(로그인·안내·보통)이든 같은 창이라 여기 한 곳에서 한꺼번에 움직인다.
		if (sherbet_ghost)
		{
			const float k = s_sherbet_closing / kSherbetCloseSec; // 1 → 0
			sherbet::fade_window(sherbet_root_window, k * k, (1.0f - k) * 8.0f, 1.0f - (1.0f - k) * 0.03f);
		}
		else if (s_sherbet_open_t < 1.0f)
		{
			const float k = 1.0f - s_sherbet_open_t, e = 1.0f - k * k * k;
			sherbet::fade_window(sherbet_root_window, e, (1.0f - e) * 12.0f, 0.965f + 0.035f * e);
		}

		if (!_editors.empty() && !sherbet_ghost)
		{
			if (ImGui::Begin(_("Edit###editor"), nullptr, ImGuiWindowFlags_NoFocusOnAppearing) &&
				ImGui::BeginTabBar("editor_tabs"))
			{
				for (auto it = _editors.begin(); it != _editors.end();)
				{
					std::string title = it->entry_point_name.empty() ? it->file_path.filename().u8string() : it->entry_point_name;
					title += " ###editor" + std::to_string(std::distance(_editors.begin(), it));

					bool is_open = true;
					ImGuiTabItemFlags flags = ImGuiTabItemFlags_None;
					if (it->editor.is_modified())
						flags |= ImGuiTabItemFlags_UnsavedDocument;
					if (it->selected)
						flags |= ImGuiTabItemFlags_SetSelected;

					if (ImGui::BeginTabItem(title.c_str(), &is_open, flags))
					{
						draw_code_editor(*it);
						ImGui::EndTabItem();
					}

					it->selected = false;

					if (!is_open)
						it = _editors.erase(it);
					else
						++it;
				}

				ImGui::EndTabBar();
			}
			ImGui::End();
		}
	}

#if RESHADE_ADDON == 1
	if (addon_enabled)
#endif
#if RESHADE_ADDON
	{
		for (const addon_info &info : addon_loaded_info)
		{
			for (const addon_info::overlay_callback &widget : info.overlay_callbacks)
			{
				if (widget.title == "OSD" ? show_splash_window : !_show_overlay)
					continue;
				// SHERBET: 순정 메뉴 창(###home 등)에 붙으려는 오버레이는 건너뛴다 — 여기엔 그 창이 없어 빈 창만 새로 생긴다.
				if (sherbet::addon_compat::targets_stock_window(widget.title))
					continue;

				if (ImGui::Begin(widget.title.c_str(), nullptr, ImGuiWindowFlags_NoFocusOnAppearing))
					widget.callback(this);
				ImGui::End();
			}
		}

		invoke_addon_event<addon_event::reshade_overlay>(this);
	}
#endif

	if (_effects_enabled &&
		_preview_texture < _textures.size() &&
		std::any_of(_textures[_preview_texture].shared.begin(), _textures[_preview_texture].shared.end(),
			[this](const size_t effect_index) { return _effects[effect_index].rendering; }))
	{
		if (!_show_overlay)
		{
			// Create a temporary viewport window to attach image to when overlay is not open
			ImGui::SetNextWindowPos(ImVec2(0, 0));
			ImGui::SetNextWindowSize(ImVec2(imgui_io.DisplaySize.x, imgui_io.DisplaySize.y));
			ImGui::Begin("Viewport", nullptr,
				ImGuiWindowFlags_NoDecoration |
				ImGuiWindowFlags_NoNav |
				ImGuiWindowFlags_NoMove |
				ImGuiWindowFlags_NoDocking |
				ImGuiWindowFlags_NoFocusOnAppearing |
				ImGuiWindowFlags_NoBringToFrontOnFocus |
				ImGuiWindowFlags_NoBackground);
			ImGui::End();
		}

		// Scale image to fill the entire viewport by default
		ImVec2 preview_min = ImVec2(0, 0);
		ImVec2 preview_max = imgui_io.DisplaySize;

		// Positing image in the middle of the viewport when using original size
		if (_preview_size[0])
		{
			preview_min.x = (preview_max.x * 0.5f) - (_preview_size[0] * 0.5f);
			preview_max.x = (preview_max.x * 0.5f) + (_preview_size[0] * 0.5f);
		}
		if (_preview_size[1])
		{
			preview_min.y = (preview_max.y * 0.5f) - (_preview_size[1] * 0.5f);
			preview_max.y = (preview_max.y * 0.5f) + (_preview_size[1] * 0.5f);
		}

		const api::resource_view srv = _textures[_preview_texture].srv[0];
		assert(srv != 0);

		ImGui::FindWindowByName("Viewport")->DrawList->AddImage(srv.handle, preview_min, preview_max, ImVec2(0, 0), ImVec2(1, 1), _preview_size[2]);
	}

#if RESHADE_LOCALIZATION
	resources::set_current_language(prev_language);
#endif

	// SHERBET: 한글 조합 중인 글자를 입력칸 커서 자리에 그린다(input_windows.cpp 가 GCS_COMPSTR 를 읽어 둔다).
	// 리쉐이드는 **확정된** 글자만 입력칸에 넣는다. 이게 없으면 '빈집' 을 칠 때 '집' 이 다음 글자를 칠 때까지
	// 안 보였다(사용자 제보: 한 글자 더 쳐야 앞 글자가 보인다). 커서 뒤 글자를 가리도록 입력칸 바탕을 깔고
	// 밑줄을 긋는다 — 아직 확정 전이라는 표시. 글자 크기는 그 입력칸의 크기 그대로라 폰트를 새로 굽지 않는다.
	if (_input != nullptr && _imgui_context->PlatformImeData.WantVisible && !_input->text_composition().empty())
	{
		const ImGuiPlatformImeData &ime = _imgui_context->PlatformImeData;
		const std::wstring &wcomp = _input->text_composition();
		std::string comp(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, wcomp.c_str(), static_cast<int>(wcomp.size()), nullptr, 0, nullptr, nullptr)), '\0');
		WideCharToMultiByte(CP_UTF8, 0, wcomp.c_str(), static_cast<int>(wcomp.size()), comp.data(), static_cast<int>(comp.size()), nullptr, nullptr);
		ImFont *const font = ImGui::GetFont();
		const float size = ime.InputLineHeight;
		const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, comp.c_str());
		const ImVec2 p(ime.InputPos.x + 1.0f, ime.InputPos.y);
		const sherbet::theme &t = sherbet::active_theme();
		ImDrawList *const dl = ImGui::GetForegroundDrawList();
		dl->AddRectFilled(ImVec2(p.x - 1.0f, p.y), ImVec2(p.x + ts.x + 2.0f, p.y + size + 1.0f), sherbet::with_alpha(t.panel, 255));
		dl->AddText(font, size, p, sherbet::with_alpha(t.text, 255), comp.c_str());
		dl->AddLine(ImVec2(p.x, p.y + size), ImVec2(p.x + ts.x, p.y + size), sherbet::with_alpha(t.accent, 230), 1.5f);
	}

	// Disable keyboard shortcuts while typing into input boxes
	_ignore_shortcuts |= ImGui::IsAnyItemActive();

	// Render ImGui widgets and windows
	ImGui::Render();

	if (_primary_input_handler && _input != nullptr)
	{
		const bool block_input = _input_processing_mode != 0 && (_show_overlay || _block_input_next_frame);
		const bool block_mouse_input = block_input && (imgui_io.WantCaptureMouse || _input_processing_mode == 2);
		const bool block_keyboard_input = block_input && (imgui_io.WantCaptureKeyboard || _input_processing_mode == 2);

		_input->block_mouse_input(block_mouse_input);
		_input->block_keyboard_input(block_keyboard_input);
		_input->block_mouse_cursor_warping(_show_overlay || _block_input_next_frame || block_mouse_input);
	}

	if (ImDrawData *const draw_data = ImGui::GetDrawData();
		draw_data != nullptr && draw_data->CmdListsCount != 0 && draw_data->TotalVtxCount != 0)
	{
		api::command_list *const cmd_list = _graphics_queue->get_immediate_command_list();

		if (_back_buffer_resolved != 0)
		{
			render_imgui_draw_data(cmd_list, draw_data, _back_buffer_targets[0]);
		}
		else
		{
			uint32_t back_buffer_index = get_current_back_buffer_index() * 2;
			const api::resource back_buffer_resource = _device->get_resource_from_view(_back_buffer_targets[back_buffer_index]);

			cmd_list->barrier(back_buffer_resource, api::resource_usage::present, api::resource_usage::render_target);
			render_imgui_draw_data(cmd_list, draw_data, _back_buffer_targets[back_buffer_index]);
			cmd_list->barrier(back_buffer_resource, api::resource_usage::render_target, api::resource_usage::present);
		}
	}

#ifdef SHERBET_UI_HARNESS
	// 메뉴가 닫힌 채 그려지는 것(사라지는 장면·게임 중 알림)은 본래 저장 조건(_show_overlay)에 안 걸려서 여기서 직접 찍는다.
	// 여기까지 왔다는 것 자체가 위 early-out 을 안 탔다는 뜻이다 — 탔으면 파일이 안 생긴다.
	if (_should_save_screenshot && _screenshot_save_gui && !_show_overlay)
		save_screenshot("Overlay");
#endif

	ImGui::SetCurrentContext(backup_context);
}


// SHERBET: 자동 업데이트 배너(스펙 §6 '배너 배치', §3.5, §5.4 R13).
// ⚠️ **오버레이 안에만 두면 Home 키를 안 누르는 구매자에게 영영 도달하지 않는다.**
//    그래서 홈 탭 최상단 · 인증 게이트 패널 안 · 부팅 스플래시 세 곳에서 부른다.
//    (인증 게이트 안이 특히 중요하다 — 로그인이 깨진 빌드를 구제하는 유일한 경로다.)
void reshade::runtime::draw_sherbet_update_card(bool compact)
{
	sherbet::update::controller &uc = sherbet::update::instance();

	const bool personal = uc.personalized();
	const bool done = uc.need_restart();
	const bool busy = uc.busy();
	const bool offer = uc.has_offer();
	// ⚠️ 롤백 배너는 **rolled_back_version() 으로** 판단한다. safe_mode() 로 하면 안 된다 —
	//    safe_mode 는 게이트1(마커 version == 지금 매핑된 버전)이 걸려 있어 롤백에 성공한
	//    다음 부팅부터 false 가 되는데, 그때 배너까지 사라지면 [그래도 다시 시도] 가 함께
	//    사라져 고객이 블랙리스트를 풀 방법이 영영 없어진다.
	const std::string rolled = sherbet::update::rolled_back_version();

	const sherbet::theme &t = sherbet::active_theme();
	const ImVec4 col_accent = ImGui::ColorConvertU32ToFloat4(t.accent);
	const ImVec4 col_danger = ImVec4(1.0f, 0.42f, 0.42f, 1.0f);

	if (compact)
	{
		// 스플래시 한 줄. 개인화 빌드는 아무것도 띄우지 않는다(매 실행 노이즈가 된다).
		if (personal)
			return;
		char line[320];
		if (done)
			std::snprintf(line, sizeof(line), "Sherbet \xEC\x97\x85\xEB\x8D\xB0\xEC\x9D\xB4\xED\x8A\xB8 \xEC\x99\x84\xEB\xA3\x8C \xC2\xB7 " "\xEA\xB2\x8C\xEC\x9E\x84\xEC\x9D\x84 \xEA\xBB\x90\xEB\x8B\xA4 \xEC\xBC\x9C\xEB\xA9\xB4 v%s \xEA\xB0\x80 \xEC\xA0\x81\xEC\x9A\xA9\xEB\x8F\xBC\xEC\x9A\x94", uc.offer_version().c_str()); // "업데이트 완료 · 게임을 껐다 켜면 v… 가 적용돼요"
		else if (busy)
			std::snprintf(line, sizeof(line), "Sherbet \xEC\x97\x85\xEB\x8D\xB0\xEC\x9D\xB4\xED\x8A\xB8 %d%%", static_cast<int>(uc.progress() * 100.0f)); // "업데이트 …%"
		else if (offer)
			std::snprintf(line, sizeof(line), "Sherbet \xEC\x83\x88 \xEB\xB2\x84\xEC\xA0\x84 v%s \xC2\xB7 " "Home \xED\x82\xA4\xEB\xA5\xBC \xEB\x88\x8C\xEB\x9F\xAC\xEC\x84\x9C \xEC\x97\x85\xEB\x8D\xB0\xEC\x9D\xB4\xED\x8A\xB8\xED\x95\x98\xEC\x84\xB8\xEC\x9A\x94", uc.offer_version().c_str()); // "새 버전 v… · Home 키를 눌러서 업데이트하세요"
		else if (!rolled.empty())
			std::snprintf(line, sizeof(line), "Sherbet v%s \xEC\x97\x85\xEB\x8D\xB0\xEC\x9D\xB4\xED\x8A\xB8\xEB\xA5\xBC \xEB\x90\x98\xEB\x8F\x8C\xEB\xA0\xB8\xEC\x96\xB4\xEC\x9A\x94 \xC2\xB7 " "Home \xED\x82\xA4", rolled.c_str()); // "v… 업데이트를 되돌렸어요 · Home 키"
		else
			return;
		ImGui::TextColored(col_accent, "%s", line);
		return;
	}

	if (!personal && !done && !busy && !offer && rolled.empty())
		return; // 그릴 것이 없다

	sherbet::begin_card("##sherbet_update_card");

	if (personal)
	{
		// 개인화 빌드 보호: 공용 릴리스가 각인·전용 프리셋을 지우고 노드락을 조용히 끈다.
		ImGui::TextDisabled(ICON_FK_INFO_CIRCLE "  \xEA\xB0\x9C\xEC\x9D\xB8 \xEB\xB9\x8C\xEB\x93\x9C\xEB\x8A\x94 \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C\xEB\xA1\x9C \xEB\xAC\xB8\xEC\x9D\x98\xED\x95\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"); // "개인 빌드는 디스코드로 문의해 주세요"
		sherbet::end_card();
		return;
	}

	// ── 롤백 안내 + 복구 수단(§5.4 R13) ────────────────────────────────────
	if (!rolled.empty())
	{
		ImGui::TextColored(col_danger, ICON_FK_UNDO "  v%s \xEC\x97\x85\xEB\x8D\xB0\xEC\x9D\xB4\xED\x8A\xB8\xEA\xB0\x80 \xEC\x8B\xA4\xED\x8C\xA8\xED\x95\xB4\xEC\x84\x9C \xEC\x9D\xB4\xEC\xA0\x84 \xEB\xB2\x84\xEC\xA0\x84\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x90\x98\xEB\x8F\x8C\xEB\xA0\xB8\xEC\x96\xB4\xEC\x9A\x94", rolled.c_str()); // "v… 업데이트가 실패해서 이전 버전으로 되돌렸어요"
		ImGui::TextLinkOpenURL(ICON_FK_COMMENTS "  \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEB\xAC\xB8\xEC\x9D\x98", SHERBET_DISCORD_URL); // "디스코드 문의"
		ImGui::SameLine();
		// ★ [그래도 다시 시도] — 빼지 말 것. 자동 롤백 오탐(교체 rename 이 그 순간 AV 에
		//   거부된 경우 등)의 비용을 클릭 1회로 떨어뜨린다. 이게 없으면 그 고객은 그
		//   업데이트를 영영 못 받는다.
		ImGui::BeginDisabled(busy);
		if (sherbet::pill_button(ICON_FK_REFRESH "  \xEA\xB7\xB8\xEB\x9E\x98\xEB\x8F\x84 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x8B\x9C\xEB\x8F\x84", false)) // "그래도 다시 시도"
			uc.clear_blacklist();
		ImGui::EndDisabled();
		if (done || busy || offer)
			ImGui::Separator();
	}

	if (done)
	{
		ImGui::TextColored(col_accent, ICON_FK_OK "  \xEC\x97\x85\xEB\x8D\xB0\xEC\x9D\xB4\xED\x8A\xB8 \xEC\x99\x84\xEB\xA3\x8C \xE2\x80\x94 \xEA\xB2\x8C\xEC\x9E\x84\xEC\x9D\x84 \xEA\xBB\x90\xEB\x8B\xA4 \xEC\xBC\x9C\xEB\xA9\xB4 v%s \xEA\xB0\x80 \xEC\xA0\x81\xEC\x9A\xA9\xEB\x8F\xBC\xEC\x9A\x94", uc.offer_version().c_str()); // "업데이트 완료 — 게임을 껐다 켜면 v… 가 적용돼요"
	}
	else if (busy)
	{
		const std::string st = uc.status_text(); // ⚠️ 락 안에서 복사된 값
		if (!st.empty())
			ImGui::TextUnformatted(st.c_str());
		// 폭이 좁을 때 음수가 되지 않게 자른다(ImGui 는 음수를 '남은 폭에서 빼기' 로 해석한다).
		// ⚠️ 취소 버튼 자리는 **실측한다**. 고정 110px 이었을 땐 폰트를 21 이상으로 올리면
		//    버튼이 카드 밖으로 잘려 나갔다 — 다운로드를 멈출 수 있는 유일한 버튼이다.
		static const char *const kUpdCancel = ICON_FK_CANCEL "  \xEC\xB7\xA8\xEC\x86\x8C"; // "취소"
		const float cancel_w = ImGui::CalcTextSize(kUpdCancel).x + sherbet::pill_padding.x * 2.0f;
		const float bar_w = ImMax(60.0f,
			ImGui::GetContentRegionAvail().x - cancel_w - _imgui_context->Style.ItemSpacing.x);
		ImGui::ProgressBar(uc.progress(), ImVec2(bar_w, 0.0f));
		ImGui::SameLine();
		if (sherbet::pill_button(kUpdCancel, false))
			uc.cancel();
	}
	else if (offer)
	{
		const bool mandatory = uc.is_mandatory();
		if (mandatory)
			ImGui::TextColored(col_danger, ICON_FK_EXCLAMATION_CIRCLE "  \xED\x95\x84\xEC\x88\x98 \xEC\x97\x85\xEB\x8D\xB0\xEC\x9D\xB4\xED\x8A\xB8 v%s", uc.offer_version().c_str()); // "필수 업데이트 v…"
		else
			ImGui::TextColored(col_accent, ICON_FK_DOWNLOAD "  \xEC\x83\x88 \xEB\xB2\x84\xEC\xA0\x84 v%s \xEC\x9D\xB4 \xEB\x82\x98\xEC\x99\x94\xEC\x96\xB4\xEC\x9A\x94", uc.offer_version().c_str()); // "새 버전 v… 이 나왔어요"

		// 변경내역 — 줄바꿈을 그대로 렌더한다(json_string 이 \n 을 실제 개행으로 푼다).
		// 표시 전용이므로 길이만 자른다. 서버 오타 하나가 배너를 화면 밖으로 밀지 않게.
		std::string notes = uc.offer_notes();
		if (notes.size() > 600)
		{
			notes.resize(600);
			// ⚠️ UTF-8 경계까지 뒤로 물린다. 바이트 단위로 자르면 한글 한 글자가 반토막 나
			//    깨진 글리프가 렌더된다(notes 는 서버가 주는 임의 길이 텍스트다).
			while (!notes.empty() && (static_cast<unsigned char>(notes.back()) & 0xC0) == 0x80)
				notes.pop_back();
			if (!notes.empty() && (static_cast<unsigned char>(notes.back()) & 0x80) != 0)
				notes.pop_back(); // 후속 바이트가 잘린 선행 바이트
			notes += "\xE2\x80\xA6"; // "…"
		}
		if (!notes.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(t.text_dim));
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextUnformatted(notes.c_str());
			ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
		}

		if (sherbet::pill_button(ICON_FK_DOWNLOAD "  \xEC\x97\x85\xEB\x8D\xB0\xEC\x9D\xB4\xED\x8A\xB8", true)) // "업데이트"
			uc.begin_update();
		ImGui::SameLine();
		// ⚠️ **필수 업데이트도 세션 단위 닫기를 허용한다.** 서버 오타 하나(예: min_version
		//    9.9.9)로 전 고객 UI 를 잠그면 안 된다 — sherbet_nodelock.hpp:131 의
		//    "기록 실패 → 잠그지 않음" 원칙과 같다. 오버레이도 효과도 절대 막지 않는다.
		if (sherbet::pill_button("\xEB\x82\x98\xEC\xA4\x91\xEC\x97\x90", false)) // "나중에"
			uc.dismiss_session();
		if (mandatory)
		{
			ImGui::SameLine();
			ImGui::TextLinkOpenURL(ICON_FK_COMMENTS "  \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEB\xAC\xB8\xEC\x9D\x98", SHERBET_DISCORD_URL); // "디스코드 문의"
		}

		// ⚠️ 제안 화면에서도 상태 문구를 그린다. begin_update() 가 조용히 돌아가는 경우가
		//    있는데(페치 워커가 재시도 대기 중 등), 여기서 안 그리면 사용자는 버튼을
		//    눌러도 화면에 아무 일도 안 일어나는 것으로 보인다 — 실제 신고를 받았다.
		const std::string st_offer = uc.status_text();
		if (!st_offer.empty())
			ImGui::TextDisabled("%s", st_offer.c_str());
	}

	// 실패 사유 등(제안도 진행도 아닌데 문구가 남아 있는 경우)
	if (!done && !busy && !offer)
	{
		const std::string st = uc.status_text();
		if (!st.empty())
			ImGui::TextDisabled("%s", st.c_str());
	}

	sherbet::end_card();
}

void reshade::runtime::draw_gui_home()
{
	// (a) 홈 탭 최상단 — 오버레이를 여는 구매자가 가장 먼저 보는 자리
	draw_sherbet_update_card(false);

	// 현재 버전 + [지금 확인].
	// ⚠️ **카드 안에 넣으면 안 된다.** draw_sherbet_update_card 는 보여줄 것이 없으면
	//    통째로 조기 반환한다(평상시 홈에 빈 카드가 뜨지 않게 하려는 것이고, 그 동작이
	//    맞다). 새 버전이 없는 평상시가 바로 그 경우라 카드 안에 둔 버튼은 영영 안
	//    그려진다 — 1.8.8 에 그렇게 나갔다.
	// 확인은 5분마다 저절로 돌므로 이 버튼은 그걸 안 기다리는 길일 뿐이다.
	{
		sherbet::update::controller &huc = sherbet::update::instance();
		// 제안·진행·완료 상태에서는 위 카드가 이미 그 이야기를 하고 있다. 또 물어볼 이유가 없다.
		if (!huc.has_offer() && !huc.busy() && !huc.need_restart())
		{
			ImGui::TextDisabled("Sherbet v%s", SHERBET_VERSION);
			ImGui::SameLine();
			if (sherbet::pill_button(ICON_FK_REFRESH "  \xEC\x97\x85\xEB\x8D\xB0\xEC\x9D\xB4\xED\x8A\xB8 \xED\x99\x95\xEC\x9D\xB8", false)) // "업데이트 확인"
				huc.recheck_now();
			ImGui::Spacing();
		}
	}

	// SHERBET: 산 기능이 꺼져 있으면 한 줄 알림(티켓 A15). 대신 켜지는 않는다.
	draw_sherbet_off_notice();

	// (b) 프리셋 줄 — 아래 이펙트 목록을 하나씩 만지기 전에 "통째로 바꾸는" 길을 먼저 보여준다.
	//     아래 스톡 프리셋 바(파일명·저장·새로 만들기)는 그대로 둔다 — 직접 만들어 쓰는 사람의
	//     동선이다. 이 줄은 그 위에 얹기만 한다.
	draw_sherbet_preset_bar();

	std::string tutorial_text;

	// It is not possible to follow some of the tutorial steps while performance mode is active, so skip them
	if (_performance_mode && _tutorial_index <= 3)
		_tutorial_index = 4;

	const float auto_save_button_spacing = 2.0f;
	const float button_width = 12.5f * ImGui::GetFontSize();

	if (_tutorial_index > 0)
	{
		if (_tutorial_index == 1)
		{
			tutorial_text = static_cast<std::string &&>(_(
				"This is the preset selection. All changes will be saved to the selected preset file.\n\n"
				"Click on the '+' button to add a new one.\n"
				"Use the right mouse button and click on the preset button to open a context menu with additional options."));

			ImGui::PushStyleColor(ImGuiCol_FrameBg, COLOR_RED);
			ImGui::PushStyleColor(ImGuiCol_Button, COLOR_RED);
		}

		const float button_height = ImGui::GetFrameHeight();
		const float button_spacing = _imgui_context->Style.ItemInnerSpacing.x;

		bool reload_preset = false;

		ImGui::BeginDisabled(is_loading());

		if (ImGui::ArrowButtonEx("<", ImGuiDir_Left, ImVec2(button_height, button_height), ImGuiButtonFlags_NoNavFocus))
			if (switch_to_next_preset(_current_preset_path.parent_path(), true))
				reload_preset = true;
		ImGui::SetItemTooltip(_("Previous preset"));

		ImGui::SameLine(0, button_spacing);

		if (ImGui::ArrowButtonEx(">", ImGuiDir_Right, ImVec2(button_height, button_height), ImGuiButtonFlags_NoNavFocus))
			if (switch_to_next_preset(_current_preset_path.parent_path(), false))
				reload_preset = true;
		ImGui::SetItemTooltip(_("Next preset"));

		ImGui::SameLine();

		ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));

		const auto browse_button_pos = ImGui::GetCursorScreenPos();
		const auto browse_button_width = ImGui::GetContentRegionAvail().x - (button_height + button_spacing + _imgui_context->Style.ItemSpacing.x + auto_save_button_spacing + button_width);

		if (ImGui::ButtonEx((_current_preset_path.stem().u8string() + "###browse_button").c_str(), ImVec2(browse_button_width, 0), ImGuiButtonFlags_NoNavFocus))
		{
			_file_selection_path = _current_preset_path;
			ImGui::OpenPopup("##browse");
		}

		if (_preset_is_modified)
			ImGui::RenderBullet(ImGui::GetWindowDrawList(), browse_button_pos + ImVec2(browse_button_width - ImGui::GetFontSize() * 0.5f - _imgui_context->Style.FramePadding.x, button_height * 0.5f), ImGui::GetColorU32(ImGuiCol_Text));

		ImGui::PopStyleVar();

		if (_input != nullptr &&
			ImGui::BeginPopupContextItem())
		{
			auto preset_shortcut_it = std::find_if(_preset_shortcuts.begin(), _preset_shortcuts.end(),
				[this](const preset_shortcut &shortcut) { return shortcut.preset_path == _current_preset_path; });

			preset_shortcut shortcut;
			if (preset_shortcut_it != _preset_shortcuts.end())
				shortcut = *preset_shortcut_it;
			else
				shortcut.preset_path = _current_preset_path;

			ImGui::SetNextItemWidth(18.0f * ImGui::GetFontSize());
			if (imgui::key_input_box("##toggle_key", shortcut.key_data, *_input))
			{
				if (preset_shortcut_it != _preset_shortcuts.end())
					*preset_shortcut_it = std::move(shortcut);
				else
					_preset_shortcuts.push_back(std::move(shortcut));
			}

			ImGui::EndPopup();
		}

		ImGui::SameLine(0, button_spacing);

		if (ImGui::Button(ICON_FK_FOLDER, ImVec2(button_height, button_height)))
			utils::open_explorer(_current_preset_path);
		ImGui::SetItemTooltip(_("Open folder in explorer"));

		ImGui::SameLine();

		// Cannot save in performance mode, since there are no variables to retrieve values from then
		ImGui::BeginDisabled(_performance_mode || _is_in_preset_transition);

		const bool was_auto_save_preset = _auto_save_preset;

		if (imgui::toggle_button(
				(was_auto_save_preset ? _("Auto Save on") : _("Auto Save")) + "###auto_save",
				_auto_save_preset,
				(was_auto_save_preset ? 0.0f : auto_save_button_spacing) + button_width - (button_spacing + button_height) * (was_auto_save_preset ? 2 : 3)))
		{
			if (!was_auto_save_preset)
				save_current_preset();
			save_config();

			_preset_is_modified = false;
		}

		ImGui::SetItemTooltip(_("Save current preset automatically on every modification."));

		if (was_auto_save_preset)
		{
			ImGui::SameLine(0, button_spacing + auto_save_button_spacing);
		}
		else
		{
			ImGui::SameLine(0, button_spacing);

			ImGui::BeginDisabled(!_preset_is_modified);

			if (imgui::confirm_button(ICON_FK_UNDO, button_height, _("Do you really want to reset all effects?")))
				reload_preset = true;

			ImGui::SetItemTooltip(_("Reset all effects to those of the current preset."));

			ImGui::EndDisabled();

			ImGui::SameLine(0, button_spacing);
		}

		const auto save_and_clean_preset = _auto_save_preset || (_imgui_context->IO.KeyCtrl || _imgui_context->IO.KeyShift);

		if (ImGui::ButtonEx(ICON_FK_FLOPPY, ImVec2(button_height, button_height), ImGuiButtonFlags_NoNavFocus))
		{
			if (save_and_clean_preset)
				ini_file::load_cache(_current_preset_path).clear();
			save_current_preset();
			ini_file::flush_cache(_current_preset_path);

			_preset_is_modified = false;
		}

		ImGui::SetItemTooltip(save_and_clean_preset ?
			_("Clean up and save the current preset (removes all values for disabled effects).") : _("Save the current preset."));

		ImGui::EndDisabled();

		ImGui::SameLine(0, button_spacing);
		if (ImGui::ButtonEx(ICON_FK_PLUS, ImVec2(button_height, button_height), ImGuiButtonFlags_NoNavFocus | ImGuiButtonFlags_PressedOnClick))
		{
			_inherit_current_preset = false;
			_template_preset_path.clear();
			_file_selection_path = _current_preset_path.parent_path();
			ImGui::OpenPopup("##create");
		}

		ImGui::SetItemTooltip(_("Add a new preset."));

		ImGui::EndDisabled();

		ImGui::SetNextWindowPos(browse_button_pos + ImVec2(-_imgui_context->Style.WindowPadding.x, ImGui::GetFrameHeightWithSpacing()));
		if (imgui::file_dialog("##browse", _file_selection_path, std::max(browse_button_width, 450.0f), { L".ini", L".txt" }, { _config_path, g_reshade_base_path / L"ReShade.ini" }))
		{
			std::error_code ec;
			resolve_path(_file_selection_path, ec);

			// Check that this is actually a valid preset file
			if (ini_file::load_cache(_file_selection_path).has({}, "Techniques"))
			{
				reload_preset = true;
				_current_preset_path = _file_selection_path;
			}
			else
			{
				ini_file::clear_cache(_file_selection_path);
				ImGui::OpenPopup("##preseterror");
			}
		}

		if (ImGui::BeginPopup("##create"))
		{
			ImGui::Checkbox(_("Inherit current preset"), &_inherit_current_preset);

			if (!_inherit_current_preset)
				imgui::file_input_box(_("Template"), nullptr, _template_preset_path, _file_selection_path, { L".ini", L".txt" });

			if (ImGui::IsWindowAppearing())
				ImGui::SetKeyboardFocusHere();

			char preset_name[260] = "";
			if (ImGui::InputText(_("Preset name"), preset_name, sizeof(preset_name), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCharFilter, &is_invalid_filename_element) && preset_name[0] != '\0')
			{
				std::filesystem::path new_preset_path = _current_preset_path.parent_path() / std::filesystem::u8path(preset_name);
				if (new_preset_path.extension() != L".ini" && new_preset_path.extension() != L".txt")
					new_preset_path += L".ini";

				std::error_code ec;
				resolve_path(new_preset_path, ec);

				if (const std::filesystem::file_type file_type = std::filesystem::status(new_preset_path, ec).type();
					file_type != std::filesystem::file_type::directory)
				{
					reload_preset =
						file_type == std::filesystem::file_type::not_found ||
						ini_file::load_cache(new_preset_path).has({}, "Techniques");

					if (file_type == std::filesystem::file_type::not_found)
					{
						if (_inherit_current_preset)
						{
							_current_preset_path = new_preset_path;
							save_current_preset();
						}
						else if (!_template_preset_path.empty() && !std::filesystem::copy_file(_template_preset_path, new_preset_path, std::filesystem::copy_options::overwrite_existing, ec))
						{
							log::message(log::level::error, "Failed to copy preset template '%s' to '%s' with error code %d!", _template_preset_path.u8string().c_str(), new_preset_path.u8string().c_str(), ec.value());
						}
					}
				}

				if (reload_preset)
				{
					ImGui::CloseCurrentPopup();
					_current_preset_path = new_preset_path;
				}
				else
				{
					ImGui::SetKeyboardFocusHere(-1);
				}
			}

			ImGui::EndPopup();
		}

		if (ImGui::BeginPopup("##preseterror"))
		{
			ImGui::TextColored(COLOR_RED, _("The selected file is not a valid preset!"));
			ImGui::EndPopup();
		}

		if (reload_preset)
		{
			save_config();
			load_current_preset();

			if (_preset_is_incomplete)
				ImGui::OpenPopup("##presetincomplete");

			_show_splash = true;
			_preset_is_modified = false;
			_last_preset_switching_time = _last_present_time;
			_is_in_preset_transition = true;

#if RESHADE_ADDON
			if (!is_loading()) // Will be called by 'update_effects' when 'load_current_preset' forced a reload
				invoke_addon_event<addon_event::reshade_set_current_preset_path>(this, _current_preset_path.u8string().c_str());
#endif
		}

		if (ImGui::BeginPopup("##presetincomplete"))
		{
			ImGui::TextColored(COLOR_RED, _("The selected preset uses unknown effects. Please install all required effect files!"));
			ImGui::EndPopup();
		}

		if (_tutorial_index == 1)
			ImGui::PopStyleColor(2);
	}
	else
	{
		tutorial_text = static_cast<std::string &&>(_(
			"Welcome! Since this is the first time you start ReShade, we'll go through a quick tutorial covering the most important features.\n\n"
			"If you have difficulties reading this text, press the 'Ctrl' key and adjust the font size with your mouse wheel. "
			"The window size is variable as well, just grab the right edge and move it around.\n\n"
			"You can also use the keyboard for navigation in case mouse input does not work. Use the arrow keys to navigate, space bar to confirm an action or enter a control and the 'Esc' key to leave a control. "
			"Press 'Ctrl + Tab' to switch between tabs and windows (use this to focus this page in case the other navigation keys do not work at first).\n\n"
			"Click on the 'Continue' button to continue the tutorial."));
	}

	if (_tutorial_index > 1)
	{
		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();
	}

	if (_reload_remaining_effects != std::numeric_limits<size_t>::max())
	{
		ImGui::SetCursorPos(ImGui::GetWindowSize() * 0.5f - ImVec2(21, 21));
		imgui::spinner((_effects.size() - _reload_remaining_effects) / float(_effects.size()), 16.0f * ImGui::GetFontSize() / 13, 10.0f * ImGui::GetFontSize() / 13);
		return; // Cannot show techniques and variables while effects are loading, since they are being modified in other threads during that time
	}

	if (_tutorial_index > 1)
	{
		if (imgui::search_input_box(_effect_filter, sizeof(_effect_filter), -((_variable_editor_tabs ? 1 : 2) * (_imgui_context->Style.ItemSpacing.x + 2.0f + button_width))))
		{
			_effects_expanded_state = 3;

			for (technique &tech : _techniques)
			{
				std::string_view label = tech.annotation_as_string("ui_label");
				if (label.empty())
					label = tech.name;

				tech.hidden = tech.annotation_as_int("hidden") != 0 || !(string_contains(label, _effect_filter) || string_contains(_effects[tech.effect_index].source_file.filename().u8string(), _effect_filter));
			}
		}

		ImGui::SameLine();

		ImGui::BeginDisabled(_is_in_preset_transition);

		if (ImGui::Button(_("Active to top"), ImVec2(auto_save_button_spacing + button_width, 0)))
		{
			std::vector<size_t> technique_indices = _technique_sorting;

			for (auto it = technique_indices.begin(), target_it = it; it != technique_indices.end(); ++it)
			{
				const technique &tech = _techniques[*it];

				if (tech.enabled || tech.toggle_key_data[0] != 0)
				{
					target_it = std::rotate(target_it, it, std::next(it));
				}
			}

			reorder_techniques(std::move(technique_indices));

			if (_auto_save_preset)
				save_current_preset();
			else
				_preset_is_modified = true;
		}

		ImGui::EndDisabled();

		if (!_variable_editor_tabs)
		{
			ImGui::SameLine();

			if (ImGui::Button((_effects_expanded_state & 2) ? _("Collapse all") : _("Expand all"), ImVec2(auto_save_button_spacing + button_width, 0)))
				_effects_expanded_state = (~_effects_expanded_state & 2) | 1;
		}

		if (_tutorial_index == 2)
		{
			tutorial_text = static_cast<std::string &&>(_(
				"This is the list of effects. It contains all effects exposed by effect files (.fx) found in the effect search paths specified in the settings.\n\n"
				"Enter text in the \"Search\" box at the top to filter it and search for specific effects.\n\n"
				"Click on an effect to enable or disable it or drag it to a new location in the list to change the order in which the effects are applied (from top to bottom).\n"
				"Use the right mouse button and click on an item to open a context menu with additional options."));

			ImGui::PushStyleColor(ImGuiCol_Border, COLOR_RED);
		}

		ImGui::Spacing();

		if (!_last_reload_successful && sherbet_fx_errors_matter()) // SHERBET: 안 쓰는 효과의 실패는 아래 목록에서 흐리게만
		{
			ImGui::PushTextWrapPos();
			ImGui::PushStyleColor(ImGuiCol_Text, COLOR_RED);
			ImGui::TextUnformatted(_("There were errors loading some effects."));
			ImGui::TextUnformatted(_("Hover the cursor over any red entries below to see the related error messages and/or check the log for more details if there are none."));
			ImGui::PopStyleColor();
			ImGui::PopTextWrapPos();
			ImGui::Spacing();
		}

		if (!_effects_enabled)
		{
			ImGui::Text(_("Effects are disabled. Press '%s' to enable them again."), input::key_name(_effects_key_data).c_str());
			ImGui::Spacing();
		}

		// SHERBET: 위 프리셋 줄과 짝이 되는 라벨. "프리셋 = 통째로 / 이펙트 = 하나씩" 이
		//          한눈에 읽혀야, 아래 목록을 일일이 켜고 끄는 것이 유일한 조작으로 보이지 않는다.
		ImGui::TextDisabled("%s", ICON_FK_SLIDERS "  \xEC\x9D\xB4\xED\x8E\x99\xED\x8A\xB8 \xE2\x80\x94 \xEC\xA7\x81\xEC\xA0\x91 \xEC\x84\xB8\xEB\xB0\x80\xED\x95\x98\xEA\xB2\x8C \xEC\xA1\xB0\xEC\xA0\x88"); // "이펙트 — 직접 세밀하게 조절"
		ImGui::Spacing();

		float bottom_height = _variable_editor_height;
		bottom_height = std::max(bottom_height, 20.0f);
		bottom_height = ImGui::GetFrameHeightWithSpacing() + _imgui_context->Style.ItemSpacing.y + (
			_performance_mode ? ImGui::GetFrameHeightWithSpacing() /* SHERBET: 성능 모드 안내 한 줄 */ : (17 /* splitter */ + (bottom_height + (_tutorial_index == 3 ? 175 : 0))));
		bottom_height = std::min(bottom_height, ImGui::GetContentRegionAvail().y - 20.0f);

		if (ImGui::BeginChild("##techniques", ImVec2(0, -bottom_height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse))
		{
			sherbet::smooth_scroll();
			if (_effect_load_skipping && _show_force_load_effects_button)
			{
				const size_t skipped_effects = std::count_if(_effects.cbegin(), _effects.cend(),
					[](const effect &effect) { return effect.skipped; });

				if (skipped_effects > 0)
				{
					char label[64] = "";
					ImFormatString(label, IM_ARRAYSIZE(label), _("Force load all effects (%zu remaining)") + "###force_reload_button", skipped_effects);

					if (ImGui::ButtonEx(label, ImVec2(ImGui::GetContentRegionAvail().x, 0)))
					{
						reload_effects(true);

						ImGui::EndChild();
						return;
					}
				}
			}

			draw_technique_editor();
		}
		ImGui::EndChild();

		if (_tutorial_index == 2)
			ImGui::PopStyleColor();
	}

	if (_tutorial_index > 2 && !_performance_mode)
	{
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
		ImGui::ButtonEx("##splitter", ImVec2(ImGui::GetContentRegionAvail().x, 5));
		ImGui::PopStyleVar();

		if (ImGui::IsItemHovered())
			ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
		if (ImGui::IsItemActive())
		{
			ImVec2 move_delta = _imgui_context->IO.MouseDelta;
			move_delta += ImGui::GetKeyMagnitude2d(ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight, ImGuiKey_GamepadLStickUp, ImGuiKey_GamepadLStickDown) * _imgui_context->IO.DeltaTime * 500.0f;

			_variable_editor_height = std::max(_variable_editor_height - move_delta.y, 0.0f);
			save_config();
		}

		if (_tutorial_index == 3)
		{
			tutorial_text = static_cast<std::string &&>(_(
				"This is the list of variables. It contains all tweakable options the active effects expose. Values here apply in real-time.\n\n"
				"Press 'Ctrl' and click on a widget to manually edit the value (can also hold 'Ctrl' while adjusting the value in a widget to have it ignore any minimum or maximum values).\n"
				"Use the right mouse button and click on an item to open a context menu with additional options.\n\n"
				"Once you have finished tweaking your preset, be sure to enable the 'Performance Mode' check box. "
				"This will reload all effects into a more optimal representation that can give a performance boost, but disables variable tweaking and this list."));

			ImGui::PushStyleColor(ImGuiCol_Border, COLOR_RED);
		}

		const float bottom_height = ImGui::GetFrameHeightWithSpacing() + _imgui_context->Style.ItemSpacing.y + (_tutorial_index == 3 ? 175 : 0);

		if (ImGui::BeginChild("##variables", ImVec2(0, -bottom_height), ImGuiChildFlags_Borders))
			draw_variable_editor();
		ImGui::EndChild();

		if (_tutorial_index == 3)
			ImGui::PopStyleColor();
	}
	else if (_tutorial_index > 2 && _performance_mode)
	{
		// SHERBET: 성능 모드에서는 세부 조절 패널이 통째로 사라져서 "조절하는 곳이 없어졌어요" 문의가 왔다(티켓 A20).
		// 패널 자리에 이유와 끄는 스위치를 바로 둔다(아래 줄의 성능 모드 체크와 같은 값·같은 동작).
		ImGui::AlignTextToFramePadding();
		ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s", ICON_FK_BOLT "  \xEC\x84\xB1\xEB\x8A\xA5 \xEB\xAA\xA8\xEB\x93\x9C\xEA\xB0\x80 \xEC\xBC\x9C\xEC\xA0\xB8 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94. \xEB\x81\x84\xEB\xA9\xB4 \xEC\x84\xB8\xEB\xB6\x80 \xEC\xA1\xB0\xEC\xA0\x88\xEC\x9D\xB4 \xEB\xB3\xB4\xEC\x97\xAC\xEC\x9A\x94."); // "성능 모드가 켜져 있어요. 끄면 세부 조절이 보여요."
		ImGui::SameLine();
		ImGui::BeginDisabled(is_loading());
		if (ImGui::Checkbox(_("Performance Mode") + "##sherbet_perf_inline", &_performance_mode))
		{
			save_config();
			reload_effects();
		}
		ImGui::EndDisabled();
	}

	if (_tutorial_index > 3)
	{
		ImGui::Spacing();

		if (ImGui::Button(ICON_FK_REFRESH " " + _("Reload"), ImVec2(-(auto_save_button_spacing + button_width), 0)))
		{
			load_config(); // Reload configuration too

			if (!_no_effect_cache && (_imgui_context->IO.KeyCtrl || _imgui_context->IO.KeyShift))
				clear_effect_cache();

			reload_effects();
		}

		ImGui::SetItemTooltip(_("Reload all effects (can hold 'Ctrl' while clicking to clear the effect cache before loading)."));

		ImGui::SameLine();

		if (ImGui::Checkbox(_("Performance Mode"), &_performance_mode))
		{
			save_config();
			reload_effects(); // Reload effects after switching
		}

		ImGui::SetItemTooltip(_("Reload all effects into a more optimal representation that can give a performance boost, but disables variable tweaking."));
	}
	else
	{
		const float max_frame_width = ImGui::GetContentRegionAvail().x;
		const float max_frame_height = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeight() - _imgui_context->Style.ItemSpacing.y;
		const float required_frame_height =
			ImGui::CalcTextSize(tutorial_text.data(), tutorial_text.data() + tutorial_text.size(), false, max_frame_width - _imgui_context->Style.FramePadding.x * 2).y +
			_imgui_context->Style.FramePadding.y * 2;

		if (ImGui::BeginChild("##tutorial", ImVec2(max_frame_width, std::min(max_frame_height, required_frame_height)), ImGuiChildFlags_FrameStyle))
		{
			ImGui::PushTextWrapPos();
			ImGui::TextUnformatted(tutorial_text.data(), tutorial_text.data() + tutorial_text.size());
			ImGui::PopTextWrapPos();
		}
		ImGui::EndChild();

		if (_tutorial_index == 0)
		{
			if (ImGui::Button(_("Continue") + "###tutorial_button", ImVec2(max_frame_width * 0.66666666f, 0)))
			{
				_tutorial_index++;

				save_config();
			}

			ImGui::SameLine();

			if (ImGui::Button(_("Skip Tutorial"), ImVec2(max_frame_width * 0.33333333f - _imgui_context->Style.ItemSpacing.x, 0)))
			{
				_tutorial_index = 4;

				save_config();
			}
		}
		else
		{
			if (ImGui::Button((_tutorial_index == 3 ? _("Finish") : _("Continue")) + "###tutorial_button", ImVec2(max_frame_width, 0)))
			{
				_tutorial_index++;

				if (_tutorial_index == 4)
					save_config();
			}
		}
	}
}
// 선택된 커스텀 조준점 PNG 를 텍스처로 로딩한다. 내장 도형 모드거나 파일이 없으면 텍스처를 해제만 한다.
// 렌더 스레드(draw_gui)에서만 호출 — _device 사용이 안전한 시점.
// SHERBET: 긴 한 줄 안내문. TextDisabled 는 DC.TextWrapPos < 0 이면 줄바꿈하지 않고,
// 컨테이너에 가로 스크롤바가 없어 넘친 글자는 말줄임표도 없이 잘려 나간다.
// 기본 폰트(13)에서는 안 넘치지만 폰트를 16 이상으로 올리면 잘린다.
// ⚠️ BulletText 에는 쓰지 마라 — 접힌 둘째 줄이 불릿 아래가 아니라 왼쪽 끝으로 흐른다.
static void sherbet_hint(const char *text)
{
	ImGui::PushTextWrapPos(0.0f);
	ImGui::TextDisabled("%s", text);
	ImGui::PopTextWrapPos();
}

// SHERBET: 멀티키 단축키 입력 칸. 누르고 있는 동안 조합이 실시간으로 보이고, **전부 떼는 순간**
// 확정된다(판정은 sherbet_hotkey.hpp 의 step — 호스트 테스트로 검증). Backspace = 지우기, Esc = 취소.
// 원본 key_input_box 와 같은 읽기 전용 입력칸을 쓰는 이유: 칸이 활성인 동안 ImGui 가 키를 가져가고
// draw_gui 가 _ignore_shortcuts 를 세워(IsAnyItemActive) 입력 중에 다른 단축키가 터지지 않는다.
// 한 번에 하나만 입력받으므로 상태는 함수 지역 static 하나로 충분하다.
static bool sherbet_hotkey_box(const char *id, sherbet::hotkey::chord &key, const reshade::input &input, float width)
{
	namespace hk = sherbet::hotkey;
	static hk::capture cap;
	static ImGuiID cap_id = 0;
	const ImGuiID my_id = ImGui::GetID(id);
	// ` 는 리쉐이드 이름표가 'OEM ~' 라 알아보기 어렵다(사이드공지 기본키 '스페이스바 + `' 에서 지적) — 글자 그대로.
	const auto key_name = [](unsigned int vk) { return vk == 0xC0 ? std::string("`") : reshade::input::key_name(vk); };

	const bool capturing = cap_id == my_id;
	const std::string shown = capturing ? (cap.any ? hk::name(cap.best, key_name) : std::string()) : hk::name(key, key_name);
	char buf[128];
	std::snprintf(buf, sizeof(buf), "%s", shown.c_str());

	ImGui::SetNextItemWidth(width);
	ImGui::InputTextWithHint(id,
		capturing
			? "\xED\x82\xA4\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB8 \xEB\x92\xA4 \xEB\x96\xBC\xEC\x84\xB8\xEC\x9A\x94 (\xEC\xB5\x9C\xEB\x8C\x80 4\xEA\xB0\x9C)" /* 키를 누른 뒤 떼세요 (최대 4개) */
			: "\xEB\x88\x8C\xEB\x9F\xAC\xEC\x84\x9C \xEB\x8B\xA8\xEC\xB6\x95\xED\x82\xA4 \xEC\xA0\x95\xED\x95\x98\xEA\xB8\xB0" /* 눌러서 단축키 정하기 */,
		buf, sizeof(buf), ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_NoUndoRedo | ImGuiInputTextFlags_NoHorizontalScroll);

	bool changed = false;
	if (ImGui::IsItemActive())
	{
		if (!capturing)
		{
			cap = hk::capture();
			cap_id = my_id;
		}
		unsigned int held[8];
		int n = 0;
		for (unsigned int vk = 1; vk < 0xFF && n < 8; ++vk)
			if (hk::capturable(vk) && input.is_key_down(vk))
				held[n++] = vk;
		hk::chord out;
		switch (hk::step(cap, held, n, input.is_key_pressed(hk::kBackspace), input.is_key_pressed(hk::kEscape), out))
		{
		case hk::step_result::done:
			key = out;
			changed = true;
			cap_id = 0;
			ImGui::ClearActiveID();
			break;
		case hk::step_result::cleared:
			key = hk::chord();
			changed = true;
			cap_id = 0;
			ImGui::ClearActiveID();
			break;
		case hk::step_result::cancelled:
			cap_id = 0;
			ImGui::ClearActiveID();
			break;
		default:
			break;
		}
	}
	else
	{
		if (capturing)
			cap_id = 0; // 다른 곳을 눌러 칸이 꺼졌다 — 입력 취소
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
			ImGui::SetTooltip("%s", "\xEC\xB9\xB8\xEC\x9D\x84 \xEB\x88\x84\xEB\xA5\xB4\xEA\xB3\xA0 \xEC\x9B\x90\xED\x95\x98\xEB\x8A\x94 \xED\x82\xA4\xEB\xA5\xBC \xED\x95\xA8\xEA\xBB\x98 \xEB\x88\x8C\xEB\xA0\x80\xEB\x8B\xA4 \xEB\x96\xBC\xEC\x84\xB8\xEC\x9A\x94. Ctrl\xC2\xB7Shift\xC2\xB7" "Alt, \xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4 \xED\x9C\xA0\xED\x81\xB4\xEB\xA6\xAD\xC2\xB7\xEC\x98\x86\xEB\xB2\x84\xED\x8A\xBC\xEA\xB9\x8C\xEC\xA7\x80 \xEC\xB5\x9C\xEB\x8C\x80 4\xEA\xB0\x9C. \xEC\xA7\x80\xEC\x9A\xB0\xEA\xB8\xB0 Backspace \xC2\xB7 \xEC\xB7\xA8\xEC\x86\x8C Esc" /* 칸을 누르고 원하는 키를 함께 눌렀다 떼세요. Ctrl·Shift·Alt, 마우스 휠클릭·옆버튼까지 최대 4개. 지우기 Backspace · 취소 Esc */);
	}
	return changed;
}

void reshade::runtime::sherbet_load_crosshair()
{
	_sherbet_crosshair_dirty = false;
	// ⚠️ 배경 로더와 같은 이유로 실패를 기록한다. 클래식 조준점은 오버레이 안에 미리보기가
	//    없어서, 실패하면 **게임 화면에 조준점이 아예 안 그려지는데 이유를 알 길이 없다.**
	//    '내장 도형/미선택' 은 실패가 아니라 미시도(0)다.
	_sherbet_crosshair_load = 0;
	if (_sherbet_crosshair_srv != 0) { _device->destroy_resource_view(_sherbet_crosshair_srv); _sherbet_crosshair_srv = {}; }
	if (_sherbet_crosshair_tex != 0) { _device->destroy_resource(_sherbet_crosshair_tex); _sherbet_crosshair_tex = {}; }
	_sherbet_crosshair_w = _sherbet_crosshair_h = 0;

	if (_sherbet_crosshair_builtin != 0 || _sherbet_crosshair_file.empty())
		return; // 내장 도형 모드거나 선택 파일 없음 → 이미지 불필요(미시도 0 으로 남긴다)

	const std::filesystem::path path = _config_path.parent_path() / L"Sherbet-Crosshairs" / std::filesystem::u8path(_sherbet_crosshair_file);
	std::error_code ec;
	if (!std::filesystem::exists(path, ec))
		{ _sherbet_crosshair_load = 2; return; }

	std::ifstream file(path, std::ios::binary);
	if (!file)
		{ _sherbet_crosshair_load = 2; return; }
	const std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	if (data.empty())
		{ _sherbet_crosshair_load = 2; return; }

	int w = 0, h = 0, ch = 0;
	stbi_uc *const pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(data.data()), static_cast<int>(data.size()), &w, &h, &ch, STBI_rgb_alpha);
	if (pixels == nullptr)
		{ _sherbet_crosshair_load = 2; return; }

	const api::subresource_data initial = { pixels, static_cast<uint32_t>(w * 4), static_cast<uint32_t>(w * 4 * h) };
	if (_device->create_resource(
			api::resource_desc(w, h, 1, 1, api::format::r8g8b8a8_unorm, 1, api::memory_heap::default_, api::resource_usage::shader_resource | api::resource_usage::copy_dest),
			&initial, api::resource_usage::shader_resource, &_sherbet_crosshair_tex))
	{
		if (_device->create_resource_view(_sherbet_crosshair_tex, api::resource_usage::shader_resource, api::resource_view_desc(api::format::r8g8b8a8_unorm), &_sherbet_crosshair_srv))
		{
			_sherbet_crosshair_w = w;
			_sherbet_crosshair_h = h;
			_sherbet_crosshair_load = 1;
		}
		else
		{
			_device->destroy_resource(_sherbet_crosshair_tex);
			_sherbet_crosshair_tex = {};
			_sherbet_crosshair_load = 2;
		}
	}
	else
	{
		_sherbet_crosshair_tex = {};
		_sherbet_crosshair_load = 2;
	}

	stbi_image_free(pixels);
}
// 선택된 커스텀 배경 이미지를 텍스처로 로딩한다(Sherbet-Backgrounds 폴더). 끔이거나 파일이 없으면 해제만.
// 렌더 스레드(draw_gui)에서만 호출 — _device 사용이 안전한 시점.
void reshade::runtime::sherbet_load_background()
{
	_sherbet_bg_dirty = false;
	// ⚠️ 실패를 **조용히 넘기지 않는다.** 예전엔 모든 실패 경로가 그냥 return 이라, 콤보는
	//    파일명만 보고 '선택됨' 처럼 그리는데 화면엔 아무것도 안 나오고 이유가 어디에도
	//    없었다. stb_image 는 프로그레시브/CMYK JPEG 를 못 푸는데 콤보는 .jpg 를 그대로
	//    목록에 올리므로 발생률이 낮지 않다.
	// ⚠️ '끔/미선택' 은 실패가 아니라 **미시도(0)** 다. 2 로 두면 배경을 꺼 놓은 사람에게
	//    빨간 에러가 뜬다.
	_sherbet_bg_load = 0;
	if (_sherbet_bg_srv != 0) { _device->destroy_resource_view(_sherbet_bg_srv); _sherbet_bg_srv = {}; }
	if (_sherbet_bg_tex != 0) { _device->destroy_resource(_sherbet_bg_tex); _sherbet_bg_tex = {}; }
	_sherbet_bg_w = _sherbet_bg_h = 0;

	// GIF: 끔·다른 파일·새로고침이면 풀어 둔 장면을 놓는다. 같은 파일(디바이스 리셋 뒤)이면 RAM 에 둔 것으로
	// 텍스처만 다시 만든다(sherbet_bg_anim_tick).
	const bool bg_reload = _sherbet_bg_reload;
	_sherbet_bg_reload = false;
	if (_sherbet_bg_anim != nullptr && (bg_reload || !_sherbet_bg_on || _sherbet_bg_anim->file != _sherbet_bg_file))
		sherbet_bg_anim_release();

	if (!_sherbet_bg_on || _sherbet_bg_file.empty())
		return; // 끔이거나 선택 파일 없음 → 이미지 불필요(미시도 0 으로 남긴다)

	const std::filesystem::path path = _config_path.parent_path() / L"Sherbet-Backgrounds" / std::filesystem::u8path(_sherbet_bg_file);
	std::string bg_ext = path.extension().u8string();
	std::transform(bg_ext.begin(), bg_ext.end(), bg_ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	if (bg_ext == ".gif")
	{
		// 다른 스레드에서 푼다 — 큰 GIF 도 게임이 멈추지 않는다. 첫 장면이 풀리면 tick 이 텍스처를 만든다.
		if (_sherbet_bg_anim == nullptr)
			_sherbet_bg_anim = sherbet::bganim::start(path, _sherbet_bg_file, _sherbet_bg_draw[0], _sherbet_bg_draw[1]);
		return;
	}
	std::error_code ec;
	if (!std::filesystem::exists(path, ec))
		{ _sherbet_bg_load = 2; return; }

	std::ifstream file(path, std::ios::binary);
	if (!file)
		{ _sherbet_bg_load = 2; return; }
	const std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	if (data.empty())
		{ _sherbet_bg_load = 2; return; }

	int w = 0, h = 0, ch = 0;
	stbi_uc *const pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(data.data()), static_cast<int>(data.size()), &w, &h, &ch, STBI_rgb_alpha);
	if (pixels == nullptr)
		{ _sherbet_bg_load = 2; return; }

	const api::subresource_data initial = { pixels, static_cast<uint32_t>(w * 4), static_cast<uint32_t>(w * 4 * h) };
	if (_device->create_resource(
			api::resource_desc(w, h, 1, 1, api::format::r8g8b8a8_unorm, 1, api::memory_heap::default_, api::resource_usage::shader_resource | api::resource_usage::copy_dest),
			&initial, api::resource_usage::shader_resource, &_sherbet_bg_tex))
	{
		if (_device->create_resource_view(_sherbet_bg_tex, api::resource_usage::shader_resource, api::resource_view_desc(api::format::r8g8b8a8_unorm), &_sherbet_bg_srv))
		{
			_sherbet_bg_w = w;
			_sherbet_bg_h = h;
			_sherbet_bg_load = 1;
		}
		else
		{
			_device->destroy_resource(_sherbet_bg_tex);
			_sherbet_bg_tex = {};
			_sherbet_bg_load = 2;
		}
	}
	else
	{
		_sherbet_bg_tex = {};
		_sherbet_bg_load = 2;
	}

	stbi_image_free(pixels);
}
// GIF 배경 한 프레임 — 메뉴를 그릴 때만 부른다(메뉴가 닫혀 있으면 풀기도, 올리기도, 시계도 멈춘다).
// 텍스처는 하나. 보여 줄 장이 바뀐 프레임에만 그 장을 올린다. 풀기 스레드가 앞서 풀어 둔 장(ring) 가운데
// 지금 시각의 순번 이하에서 가장 늦은 장을 고르고(sherbet_bganim.hpp pick_ready), 그보다 앞선 장은 버린다 —
// 풀기가 늦어도 애니메이션은 느려지지 않고 장이 건너뛰어질 뿐이다. 이 함수는 기다리지 않는다.
void reshade::runtime::sherbet_bg_anim_tick()
{
	const std::shared_ptr<sherbet::bganim::shared> a = _sherbet_bg_anim;
	if (a == nullptr)
		return;
	a->last_draw_ms = sherbet::bganim::steady_ms();
	const auto st = static_cast<sherbet::bganim::status>(a->state.load());

	std::lock_guard<std::mutex> lock(a->lock);
	int pick = -1;
	if (st == sherbet::bganim::status::playing)
	{
		a->clock_ms += static_cast<double>(_imgui_context->IO.DeltaTime) * 1000.0;
		const uint64_t target = sherbet::bganim::seq_at(a->delays, static_cast<uint64_t>(a->clock_ms));
		a->target_seq = target;
		std::vector<uint64_t> seqs;
		seqs.reserve(a->ring.size());
		for (const sherbet::bganim::ready_frame &f : a->ring)
			seqs.push_back(f.seq);
		pick = sherbet::bganim::pick_ready(seqs, target);
		if (pick < 0 && a->current.empty() && !a->ring.empty())
			pick = 0; // 아직 아무것도 안 보였다 — 첫 장부터
	}
	else if (!a->ring.empty())
	{
		pick = static_cast<int>(a->ring.size()) - 1; // 멈춘 그림·첫 장면만(깨진 GIF) — 가장 최근 것
	}

	bool changed = false;
	if (pick >= 0)
	{
		a->current.swap(a->ring[static_cast<size_t>(pick)].px);
		a->shown_seq = a->ring[static_cast<size_t>(pick)].seq;
		a->dropped += static_cast<uint64_t>(pick); // 앞선 장은 늦어서 못 보여 주고 버린다
		a->ring.erase(a->ring.begin(), a->ring.begin() + pick + 1);
		changed = true;
	}
	if (a->current.empty())
	{
		if (st == sherbet::bganim::status::failed)
		{
			_sherbet_bg_load = 2; // 첫 장면도 못 풀었다 — 사진과 같은 빨간 안내
			a->cancel = true;
			_sherbet_bg_anim.reset();
		}
		return;
	}

	const uint32_t pitch = static_cast<uint32_t>(a->w) * 4u;
	const api::subresource_data data = { a->current.data(), pitch, pitch * static_cast<uint32_t>(a->h) };
	if (_sherbet_bg_tex == 0)
	{
		// 처음 또는 디바이스 리셋 뒤 — 지금 장(current)으로 텍스처를 만든다.
		if (!_device->create_resource(
				api::resource_desc(a->w, a->h, 1, 1, api::format::r8g8b8a8_unorm, 1, api::memory_heap::default_, api::resource_usage::shader_resource | api::resource_usage::copy_dest),
				&data, api::resource_usage::shader_resource, &_sherbet_bg_tex))
		{
			_sherbet_bg_tex = {};
			_sherbet_bg_load = 2;
			a->cancel = true;
			_sherbet_bg_anim.reset();
			return;
		}
		if (!_device->create_resource_view(_sherbet_bg_tex, api::resource_usage::shader_resource, api::resource_view_desc(api::format::r8g8b8a8_unorm), &_sherbet_bg_srv))
		{
			_device->destroy_resource(_sherbet_bg_tex);
			_sherbet_bg_tex = {};
			_sherbet_bg_load = 2;
			a->cancel = true;
			_sherbet_bg_anim.reset();
			return;
		}
		_sherbet_bg_w = a->w;
		_sherbet_bg_h = a->h;
		_sherbet_bg_load = 1;
	}
	else if (changed)
	{
		api::command_list *const cmd_list = _graphics_queue->get_immediate_command_list();
		cmd_list->barrier(_sherbet_bg_tex, api::resource_usage::shader_resource, api::resource_usage::copy_dest);
		cmd_list->update_texture_region(data, _sherbet_bg_tex, 0);
		cmd_list->barrier(_sherbet_bg_tex, api::resource_usage::copy_dest, api::resource_usage::shader_resource);
	}
	else
	{
		return;
	}
	++a->uploads;
}
void reshade::runtime::sherbet_bg_anim_release()
{
	if (_sherbet_bg_anim == nullptr)
		return;
	// 풀기 스레드는 cancel 을 보고 다음 장 앞에서 끝난다(디코더 캔버스·파일 바이트는 그 스레드가 놓는다).
	// 풀어 둔 장과 지금 장은 여기서 바로 놓는다.
	_sherbet_bg_anim->cancel = true;
	{
		std::lock_guard<std::mutex> lock(_sherbet_bg_anim->lock);
		std::deque<sherbet::bganim::ready_frame>().swap(_sherbet_bg_anim->ring);
		std::vector<uint8_t>().swap(_sherbet_bg_anim->current);
		std::vector<uint32_t>().swap(_sherbet_bg_anim->delays);
	}
	_sherbet_bg_anim.reset();
}

// ── SHERBET: 유료 기능 잠금 ──────────────────────────────────────────────────
// 잠긴 기능은 **숨기지 않는다.** 지금까지 잠금 기능(custompicture)은 그냥 안 보이게
// 처리했는데, 안 보이는 기능은 한 개도 안 팔린다 — 있는 줄도 모르는 걸 살 수는 없다.
// 그래서 잠긴 상태는 "빈 자리"가 아니라 **진열대**다. 구매자가 실제로 제일 많이 보게 될
// 화면이 이쪽이므로, 여기 들이는 공을 아끼면 안 된다.
//
// 잠금 카드 한 장의 구성:
//   머리(sherbet_draw_lock_header)  자물쇠 배너 + 이름 + 한 줄 소개  → "이게 뭐냐"
//   가운데(호출부)                  진짜 렌더러 + 예시 데이터        → "말고 보여줘"
//   발(sherbet_draw_lock_footer)    사면 생기는 것 + 구매/불러오기   → "그래서 뭘 하면 되냐"

// 잠금 판정의 호출부 단일 입구. 서버 엔타이틀 + 판매자 미리보기 스위치.
bool reshade::runtime::sherbet_feature_unlocked(const char *id) const
{
	return sherbet::paid::unlocked(id, sherbet::has_feature(id), _sherbet_lock_preview);
}

// 라운드 알약 안에 글자 하나. 배지/칩용(클릭 없음).
static void sherbet_lock_chip(const char *text, ImU32 bg, ImU32 fg)
{
	ImDrawList *const dl = ImGui::GetWindowDrawList();
	const ImVec2 ts = ImGui::CalcTextSize(text);
	const ImVec2 pad(9.0f, 3.0f);
	const ImVec2 p0 = ImGui::GetCursorScreenPos();
	const ImVec2 p1(p0.x + ts.x + pad.x * 2.0f, p0.y + ts.y + pad.y * 2.0f);
	dl->AddRectFilled(p0, p1, bg, (p1.y - p0.y) * 0.5f);
	dl->AddText(ImVec2(p0.x + pad.x, p0.y + pad.y), fg, text);
	ImGui::Dummy(ImVec2(p1.x - p0.x, p1.y - p0.y));
}

void reshade::runtime::sherbet_draw_lock_header(const sherbet::paid::feature &f)
{
	const sherbet::theme &t = sherbet::active_theme();
	ImDrawList *const dl = ImGui::GetWindowDrawList();

	// 상단 그라디언트 띠 — 테마 마켓 카드와 **같은** 시각 언어를 쓴다(새 언어를 만들지 않는다).
	const ImVec2 p = ImGui::GetCursorScreenPos();
	const float bw = ImGui::GetContentRegionAvail().x;
	constexpr float kBandH = 46.0f;
	dl->AddRectFilledMultiColor(p, ImVec2(p.x + bw, p.y + kBandH), t.bg1, t.accent, t.accent, t.bg1);
	// 자물쇠는 띠 위에 크게 — 첫 시선이 "잠겨 있다"에 닿아야 다음 줄을 읽는다.
	const ImVec2 lk = ImGui::CalcTextSize(ICON_FK_LOCK);
	dl->AddText(ImVec2(p.x + 14.0f, p.y + (kBandH - lk.y) * 0.5f), sherbet::with_alpha(t.text, 235), ICON_FK_LOCK);
	// 칩 한 줄이 들어갈 자리를 남기고 띠 높이만큼 커서를 내린다. 글꼴이 커지면 이 값이
	// 음수가 될 수 있으므로 클램프한다(음수 Dummy 는 레이아웃을 거꾸로 밀어 카드가 깨진다).
	ImGui::Dummy(ImVec2(bw, ImMax(1.0f, kBandH - ImGui::GetTextLineHeight() - 6.0f)));

	// "유료 기능" 칩 — 오른쪽 끝에 붙여 띠와 겹치게 둔다.
	static const char *const kLockPaid = "\xEC\x9C\xA0\xEB\xA3\x8C \xEA\xB8\xB0\xEB\x8A\xA5"; // "유료 기능"
	const float chip_w = ImGui::CalcTextSize(kLockPaid).x + 18.0f;
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImMax(0.0f, bw - chip_w));
	sherbet_lock_chip(kLockPaid, sherbet::with_alpha(t.bg0, 220), sherbet::with_alpha(t.accent2, 255));

	ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.3f);
	ImGui::TextUnformatted(f.name);
	ImGui::PopFont();

	// 한 줄 소개. 이름만 보여주는 건 "여기 뭔가 있다"까지만 말하는 것이라 아무것도 못 판다.
	ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(t.text));
	ImGui::TextWrapped("%s", f.pitch);
	ImGui::PopStyleColor();
	ImGui::Spacing();
}

void reshade::runtime::sherbet_draw_lock_footer(const sherbet::paid::feature &f)
{
	const sherbet::theme &t = sherbet::active_theme();

	static const char *const kLockGet = "\xEC\x9D\xB4\xEA\xB1\xB8 \xEC\x82\xAC\xEB\xA9\xB4 \xEC\x83\x9D\xEA\xB8\xB0\xEB\x8A\x94 \xEA\xB2\x83"; // "이걸 사면 생기는 것"
	static const char *const kLockBuy = ICON_FK_SHOPPING_CART "  " "\xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C\xEC\x97\x90\xEC\x84\x9C \xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x98\xEA\xB8\xB0"; // "디스코드에서 구매하기"
	static const char *const kLockFetch = ICON_FK_DOWNLOAD "  " "\xEC\x9D\xB4\xEB\xAF\xB8 \xEA\xB5\xAC\xEB\xA7\xA4\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\xA7\x80\xEA\xB8\x88 \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEA\xB8\xB0"; // "이미 구매했어요 — 지금 불러오기"
	static const char *const kLockFetchHint = "\xEA\xB5\xAC\xEB\xA7\xA4 \xED\x9B\x84 \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEC\x97\xAD\xED\x95\xA0\xEC\x9D\x84 \xEB\xB0\x9B\xEC\x95\x98\xEB\x8B\xA4\xEB\xA9\xB4 \xEC\x9D\xB4 \xEB\xB2\x84\xED\x8A\xBC \xED\x95\x9C \xEB\xB2\x88\xEC\x9C\xBC\xEB\xA1\x9C \xEB\xB0\x94\xEB\xA1\x9C \xEC\x97\xB4\xEB\xA0\xA4\xEC\x9A\x94. \xEA\xB2\x8C\xEC\x9E\x84\xEC\x9D\x84 \xEA\xBB\x90\xEB\x8B\xA4 \xEC\xBC\xA4 \xED\x95\x84\xEC\x9A\x94 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94."; // "구매 후 디스코드 역할을 받았다면 이 버튼 한 번으로 바로 열려요. 게임을 껐다 켤 필요 없어요."
	static const char *const kLockLoginHint = "\xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8 \xED\x9B\x84 '\xEB\xA7\x88\xEC\xBC\x93' \xED\x83\xAD\xEC\x97\x90\xEC\x84\x9C '\xEB\x82\xB4 \xEC\xA0\x84\xEC\x9A\xA9 \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEA\xB8\xB0'\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEC\x97\xB4\xEB\xA0\xA4\xEC\x9A\x94."; // "디스코드 로그인 후 「마켓」 탭에서 「내 전용 불러오기」를 누르면 열려요."
	static const char *const kLockGoMarket = ICON_FK_SHOPPING_CART "  " "\xEB\xA7\x88\xEC\xBC\x93 \xED\x83\xAD\xEC\x9C\xBC\xEB\xA1\x9C \xEA\xB0\x80\xEA\xB8\xB0"; // "마켓 탭으로 가기"
	static const char *const kLockLoading = "\xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEB\x8A\x94 \xEC\xA4\x91"; // "불러오는 중"
	static const char *const kLockDone = "\xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEA\xB8\xB0 \xEC\x99\x84\xEB\xA3\x8C\x21"; // "불러오기 완료!"

	ImGui::Spacing();
	ImGui::TextDisabled("%s", kLockGet);
	for (const char *b : f.bullets)
	{
		if (b == nullptr)
			break;
		ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.accent), "%s", ICON_FK_OK);
		ImGui::SameLine(0.0f, 8.0f);
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextUnformatted(b);
		ImGui::PopTextWrapPos();
	}

	ImGui::Spacing();
	// 다음 한 걸음을 눌러 준다. "디스코드로 오세요" 한 줄만 두면 "그래서 뭘 하라는 거지"에서 끝난다.
	ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(t.accent2));
	ImGui::TextLinkOpenURL(kLockBuy, SHERBET_DISCORD_URL);
	ImGui::PopStyleColor();

	// 방금 역할을 받은 사람에게 필요한 건 **재시작이 아니라 재페치**다. 그걸 여기서 바로 눌러 준다
	// (마켓 탭의 「내 전용 불러오기」와 완전히 같은 /content/me 페치다).
	// 이 안내가 없으면 산 사람이 "결제했는데 안 열려요" 로 문의를 넣게 된다.
	if (sherbet::auth::enabled() && _sherbet_auth.is_authed())
	{
		ImGui::SameLine(0.0f, 16.0f);
		if (_sherbet_auth.content_active())
		{
			const int dots = 1 + static_cast<int>(ImGui::GetTime() * 2.0) % 3; // 1~3, 애니메이션용
			char buf[96];
			snprintf(buf, sizeof(buf), ICON_FK_DOWNLOAD "  %s%.*s", kLockLoading, dots, "...");
			ImGui::BeginDisabled();
			sherbet::pill_button(buf, true);
			ImGui::EndDisabled();
		}
		else if (sherbet::pill_button(kLockFetch, true))
		{
			_sherbet_auth.begin_fetch_content();
		}
		// ⚠️ 원래 중괄호 없는 한 줄 if 였다 — 여러 줄로 늘릴 때 중괄호를 반드시 같이 넣는다.
		if (!_sherbet_auth.content_active() && _sherbet_content_done_timer > 0.0f)
		{
			ImVec4 done_col = sherbet::status_color(sherbet::status::good); // 테마 명도에 맞는 초록
			done_col.w = ImMin(1.0f, _sherbet_content_done_timer);         // 마지막 1초 페이드
			ImGui::TextColored(done_col, ICON_FK_OK "  %s", kLockDone);
		}
		ImGui::TextDisabled("%s", kLockFetchHint);
		// SHERBET: 산 줄 알았는데 잠겨 있다 → 다른 계정으로 로그인했을 수 있다(티켓 A9). 누구로 로그인했는지 보여 준다.
		if (const std::string lock_acc = _sherbet_auth.account_name(); !lock_acc.empty())
			ImGui::TextDisabled(ICON_FK_COMMENTS "  %s \xEA\xB3\x84\xEC\xA0\x95\xEC\x9C\xBC\xEB\xA1\x9C \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8\xEB\x8F\xBC \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94", lock_acc.c_str()); // "%s 계정으로 로그인돼 있어요"
		if (const std::string lock_err = _sherbet_auth.content_error(); !lock_err.empty() && !_sherbet_auth.content_active())
			ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s", lock_err.c_str()); // 불러오기가 서버에 못 닿았다(sherbet_netdiag.hpp)
	}
	else
	{
		// 아직 로그인 전(또는 오프라인 빌드) — 로그인 동선이 있는 마켓 탭으로 보낸다.
		ImGui::SameLine(0.0f, 16.0f);
		if (sherbet::pill_button(kLockGoMarket, false))
		{
			_sherbet_tab = 1;          // 「마켓」 탭
			_sherbet_market_seg = 0;   // 테마 세그먼트에 로그인/불러오기 동선이 있다
		}
		ImGui::TextDisabled("%s", kLockLoginHint);
	}
}

// SHERBET: 스프레이 차트 캔버스 한 장(배경·격자·중앙 십자·구간 궤적).
// ⚠️ 잠금 미리보기와 실제 화면이 **같은 함수**를 쓴다. 미리보기를 따로 그리면 (1) 렌더러가
//    바뀔 때 한쪽만 낡고 (2) 실물과 다른 그림을 파는 셈이 된다. 다른 것은 먹이는 데이터뿐이다.
// 반환값은 원점(= 각 구간의 첫 발 자리)이라 호출부가 그 위에 글자를 얹을 수 있다.
// pan 은 사용자가 끌어 옮긴 양이다(잠금 미리보기는 0 을 준다).
static ImVec2 sherbet_draw_spray_canvas(ImDrawList *dl, const ImVec2 &c0, const ImVec2 &c1,
	const sherbet::theme &ct, const std::vector<sherbet::spray::segment> &segs,
	const sherbet::spray::segment *focus, bool overlay5, float scale, const ImVec2 &pan = ImVec2(0.0f, 0.0f))
{
	// 원점 = 첫 발. 기본은 캔버스 한가운데고, 끌어 옮긴 만큼 밀린다.
	const ImVec2 org((c0.x + c1.x) * 0.5f + pan.x, (c0.y + c1.y) * 0.5f + pan.y);

	dl->AddRectFilled(c0, c1, sherbet::with_alpha(ct.bg1, 220), 12.0f);
	dl->PushClipRect(c0, c1, true);
	{
		// 격자 + 중앙 십자
		const ImU32 grid_col = sherbet::with_alpha(ct.border, 90);
		// ⚠️ 한계는 캔버스 절반이 아니라 **원점에서 양 끝까지 중 먼 쪽**이다. 원점을
		//    끌어 옮기면 한쪽이 절반보다 멀어져서, 절반으로 돌면 격자가 중간에 끊긴다.
		const float gx_max = ImMax(org.x - c0.x, c1.x - org.x);
		const float gy_max = ImMax(org.y - c0.y, c1.y - org.y);
		for (float gx = 0.0f; gx <= gx_max; gx += 32.0f)
		{
			dl->AddLine(ImVec2(org.x + gx, c0.y), ImVec2(org.x + gx, c1.y), grid_col);
			dl->AddLine(ImVec2(org.x - gx, c0.y), ImVec2(org.x - gx, c1.y), grid_col);
		}
		for (float gy = 0.0f; gy <= gy_max; gy += 32.0f)
		{
			dl->AddLine(ImVec2(c0.x, org.y + gy), ImVec2(c1.x, org.y + gy), grid_col);
			dl->AddLine(ImVec2(c0.x, org.y - gy), ImVec2(c1.x, org.y - gy), grid_col);
		}
		const ImU32 cross_col = sherbet::with_alpha(ct.text_dim, 160);
		dl->AddLine(ImVec2(org.x - 8.0f, org.y), ImVec2(org.x + 8.0f, org.y), cross_col, 1.5f);
		dl->AddLine(ImVec2(org.x, org.y - 8.0f), ImVec2(org.x, org.y + 8.0f), cross_col, 1.5f);

		// 한 구간을 그린다. 과거 구간은 흐리게, 강조 구간은 진하게.
		auto draw_segment = [&](const sherbet::spray::segment &s, bool strong) {
			if (s.shots.empty())
				return;
			const ImU32 lc = sherbet::with_alpha(strong ? ct.accent : ct.text_dim, strong ? 230u : 70u);
			const ImU32 pc = sherbet::with_alpha(strong ? ct.accent2 : ct.text_dim, strong ? 255u : 90u);
			ImVec2 prev(0.0f, 0.0f);
			for (std::size_t i = 0; i < s.shots.size(); ++i)
			{
				const ImVec2 p(org.x + s.shots[i].x * scale, org.y + s.shots[i].y * scale);
				if (i != 0)
					dl->AddLine(prev, p, lc, strong ? 2.0f : 1.0f);
				dl->AddCircleFilled(p, strong ? 3.5f : 2.0f, pc);
				prev = p;
			}
			// 마지막 점(= 스프레이가 끝난 자리)에 링 하나 — 일관성은 여기가 얼마나
			// 겹치는지로 보인다(종료 지점 편차와 같은 이야기).
			if (strong)
				dl->AddCircle(prev, 7.0f, sherbet::with_alpha(ct.accent, 200), 0, 1.5f);
		};

		if (overlay5)
		{
			std::size_t drawn = 0;
			for (std::size_t i = segs.size(); i > 0 && drawn < 5; --i, ++drawn)
				if (&segs[i - 1] != focus)
					draw_segment(segs[i - 1], false);
		}
		if (focus != nullptr)
			draw_segment(*focus, true);
	}
	dl->PopClipRect();
	return org;
}

// SHERBET: 스프레이 트레이너 잠금 카드 — 「에임」 탭 안의 판매 진열대.
//
// 정지 화면 한 장으로는 이 기능을 설명할 수가 없다("궤적을 보여줍니다"라는 글자는
// 아무것도 보여주지 않는다). 그래서 **진짜 차트 렌더러**에 만들어 둔 예시 스프레이를
// 먹여 실물 그대로 그린다. 강조 구간은 몇 초마다 바뀌어 겹쳐보기가 무슨 뜻인지도 보인다.
// ⚠️ 그리는 데이터는 sherbet::paid::spray_chart() 가 정한다. 잠긴 동안 사용자의 실제
//    기록은 이 함수에 들어올 수 없고, 예시라는 사실을 캔버스 안팎에 두 번 적는다 —
//    미리보기를 자기 기록으로 오해하면 그건 광고가 아니라 거짓말이 된다.
void reshade::runtime::sherbet_draw_spray_lock_card(const sherbet::paid::feature &f)
{
	static const char *const kLockExample = "\xEC\x98\x88\xEC\x8B\x9C"; // "예시"
	static const char *const kLockSprayCaption = ICON_FK_ARROW_UP " \xEC\x98\x88\xEC\x8B\x9C \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x98\xEB\xA9\xB4 \xEC\x97\xAC\xEA\xB8\xB0\xEC\x97\x90 \xEB\x82\xB4\xEA\xB0\x80 \xEC\x8F\x9C \xEA\xB8\xB0\xEB\xA1\x9D\xEC\x9D\xB4 \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C \xEA\xB7\xB8\xEB\xA0\xA4\xEC\xA0\xB8\xEC\x9A\x94"; // "↑ 예시 화면이에요 — 구매하면 여기에 내가 쏜 기록이 그대로 그려져요"

	sherbet::begin_card("##spray_lock");
	{
		sherbet_draw_lock_header(f);

		const sherbet::theme &t = sherbet::active_theme();

		// ── 예시 차트 ──
		// spray_chart(false, ...) 는 반드시 예시를 돌려준다. 실제 기록을 넘길 방법 자체가 없도록
		// **호출부에서도** 사용자 기록을 참조하지 않는다(빈 벡터를 넘긴다).
		static const std::vector<sherbet::spray::segment> kNoUserData;
		const sherbet::paid::chart_source src = sherbet::paid::spray_chart(false, kNoUserData);
		const std::vector<sherbet::spray::segment> &segs = *src.segments;

		const ImVec2 c0 = ImGui::GetCursorScreenPos();
		const float cw = ImMax(64.0f, ImGui::GetContentRegionAvail().x);
		const float ch = 200.0f;
		const ImVec2 c1(c0.x + cw, c0.y + ch);
		ImGui::Dummy(ImVec2(cw, ch));
		ImDrawList *const dl = ImGui::GetWindowDrawList();

		// 강조 구간을 2.5초마다 돌린다 — 정지 화면이 아니라 "쓰고 있는 화면"으로 보이게.
		const sherbet::spray::segment *focus = nullptr;
		if (!segs.empty())
			focus = &segs[static_cast<std::size_t>(ImGui::GetTime() / 2.5) % segs.size()];

		sherbet_draw_spray_canvas(dl, c0, c1, t, segs, focus, true, 1.6f);

		// 캔버스 안 '예시' 배지 — 스크린샷만 잘라 봐도 예시라는 걸 알 수 있어야 한다.
		if (src.is_example)
		{
			const ImVec2 ts = ImGui::CalcTextSize(kLockExample);
			const ImVec2 b0(c0.x + 10.0f, c0.y + 10.0f);
			const ImVec2 b1(b0.x + ts.x + 16.0f, b0.y + ts.y + 6.0f);
			dl->AddRectFilled(b0, b1, sherbet::with_alpha(t.bg0, 225), (b1.y - b0.y) * 0.5f);
			dl->AddText(ImVec2(b0.x + 8.0f, b0.y + 3.0f), sherbet::with_alpha(t.accent2, 255), kLockExample);
		}

		// 예시 데이터의 통계도 **실제 통계 함수**로 낸다(숫자를 지어내지 않는다).
		if (focus != nullptr)
		{
			float iv = 0.0f, spread = 0.0f;
			ImGui::TextDisabled("\xEB\xB0\x9C\xEC\x88\x98 %d", static_cast<int>(focus->shots.size())); // "발수 %d"
			if (sherbet::spray::avg_interval(*focus, iv) && iv > 0.0f)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("\xED\x8F\x89\xEA\xB7\xA0 %.0f RPM", 60.0f / iv); // "평균 %.0f RPM"
			}
			if (sherbet::spray::end_spread(segs, 5, spread))
			{
				ImGui::SameLine();
				ImGui::TextDisabled("\xEC\xA2\x85\xEB\xA3\x8C \xEC\xA7\x80\xEC\xA0\x90 \xED\x8E\xB8\xEC\xB0\xA8 %.1fpx", spread * 1.6f); // "종료 지점 편차 %.1fpx"
			}
		}
		if (src.is_example)
			ImGui::TextDisabled("%s", kLockSprayCaption);

		sherbet_draw_lock_footer(f);
	}
	sherbet::end_card();
	ImGui::Spacing();
}

// SHERBET: 「에임」 탭의 스프레이 트레이너 구획(입력 진단 + 궤적 차트). **유료 기능 'spray'.**
// 잠겨 있으면 아예 호출되지 않는다 — 잠금 판정은 draw_gui_aim() 이 한 번만 하고, 기록기 쪽
// 판정은 draw_gui() 가 같은 술어(sherbet::paid::spray_*)로 한다. 두 곳이 갈라질 수 없다.
// 설정이 바뀌었으면 true (호출부가 save_config() 를 부른다).
bool reshade::runtime::draw_gui_spray_trainer()
{
	bool modified = false;

	// ── 입력 진단 ────────────────────────────────────────────────────────────
	// ⚠️ 테스트용 임시 UI 가 아니라 영구 기능이다. 나중에 구매자가 "궤적이 안 그려져요"
	//    할 때 이 화면 하나로 진단이 끝난다 — 게임이 raw input 을 등록하지 않으면
	//    이동량을 얻을 방법이 아예 없고(스펙 §3), 그 사실을 조용히 숨기면 안 된다.
	sherbet::begin_card("##aim_diag");
	{
		const sherbet::theme &t = sherbet::active_theme();
		ImGui::TextUnformatted(ICON_FK_INFO_CIRCLE "  \xEC\x9E\x85\xEB\xA0\xA5 \xEC\xA7\x84\xEB\x8B\xA8"); // "입력 진단"
		ImGui::Spacing();

		// (1) 좌클릭 — 발사 기록의 재료. 이건 버튼만 있으면 되므로 거의 항상 동작한다.
		ImGui::TextUnformatted(ICON_FK_MOUSE_POINTER "  \xEC\xA2\x8C\xED\x81\xB4\xEB\xA6\xAD \xEA\xB0\x90\xEC\xA7\x80"); // "좌클릭 감지"
		ImGui::SameLine();
		ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.accent), "%u\xED\x9A\x8C", _sherbet_spray_clicks); // "%u회"

		// (2) 마우스 이동 — 궤적의 재료. 여기가 ❌ 면 기능의 절반이 성립하지 않는다.
		const bool raw_ok = _input != nullptr && _input->raw_mouse_available();
		if (raw_ok)
		{
			ImGui::TextColored(sherbet::status_color(sherbet::status::good), "%s", ICON_FK_OK "  \xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4 \xEC\x9D\xB4\xEB\x8F\x99 \xEC\x9D\xBD\xEA\xB8\xB0 \xEA\xB0\x80\xEB\x8A\xA5"); // "마우스 이동 읽기 가능"
			ImGui::SameLine();
			ImGui::TextDisabled("\xEB\x88\x84\xEC\xA0\x81 %llu", _sherbet_spray_move_total); // "누적 %llu"
		}
		else
		{
			ImGui::TextColored(sherbet::status_color(sherbet::status::bad), "%s", ICON_FK_CANCEL "  \xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4 \xEC\x9D\xB4\xEB\x8F\x99"); // "마우스 이동"
			ImGui::TextWrapped("%s", "\xEC\x9D\xB4 \xEA\xB2\x8C\xEC\x9E\x84\xEC\x97\x90\xEC\x84\x9C\xEB\x8A\x94 \xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4 \xEC\x9D\xB4\xEB\x8F\x99\xEC\x9D\x84 \xEC\x9D\xBD\xEC\x9D\x84 \xEC\x88\x98 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB6\xA4\xEC\xA0\x81 \xEB\x8C\x80\xEC\x8B\xA0 \xEB\xB0\x9C\xEC\x82\xAC \xEA\xB8\xB0\xEB\xA1\x9D\xEB\xA7\x8C \xED\x91\x9C\xEC\x8B\x9C\xEB\x90\xA9\xEB\x8B\x88\xEB\x8B\xA4"); // "이 게임에서는 마우스 이동을 읽을 수 없어요 — 궤적 대신 발사 기록만 표시됩니다"
		}

		ImGui::Spacing();
		// 두 토글이 모두 꺼져 있으면 기록 자체가 돌지 않는다. 숫자가 0 에서 멈춰 있는 이유를
		// 사용자가 추측하게 두지 않는다.
		if (!_sherbet_spray_live && !_sherbet_spray_chart)
			ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s", ICON_FK_WARNING "  \xEC\x8A\xA4\xED\x94\x84\xEB\xA0\x88\xEC\x9D\xB4 \xEA\xB8\xB0\xEB\xA1\x9D\xEC\x9D\xB4 \xEA\xBA\xBC\xEC\xA0\xB8 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\x95\x84\xEB\x9E\x98\xEC\x97\x90\xEC\x84\x9C \xEC\xBC\x9C\xEB\xA9\xB4 \xEC\x9D\xB4 \xEC\x88\xAB\xEC\x9E\x90\xEA\xB0\x80 \xEC\x98\xAC\xEB\x9D\xBC\xEA\xB0\x91\xEB\x8B\x88\xEB\x8B\xA4"); // "스프레이 기록이 꺼져 있어요 — 아래에서 켜면 이 숫자가 올라갑니다"
		sherbet_hint("\xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEB\xA5\xBC \xEB\x8B\xAB\xEA\xB3\xA0 \xEA\xB2\x8C\xEC\x9E\x84\xEC\x97\x90\xEC\x84\x9C \xEC\x8F\xB4 \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94 \xE2\x80\x94 \xEC\x9D\xB4 \xEC\x88\xAB\xEC\x9E\x90\xEA\xB0\x80 \xEC\x98\xAC\xEB\x9D\xBC\xEA\xB0\x80\xEB\xA9\xB4 \xEB\xA6\xAC\xEC\x89\x90\xEC\x9D\xB4\xEB\x93\x9C\xEA\xB0\x80 \xEC\x9E\x85\xEB\xA0\xA5\xEC\x9D\x84 \xEC\xA0\x9C\xEB\x8C\x80\xEB\xA1\x9C \xEB\xB3\xB4\xEA\xB3\xA0 \xEC\x9E\x88\xEB\x8A\x94 \xEA\xB1\xB0\xEC\x98\x88\xEC\x9A\x94"); // 안내
		ImGui::TextDisabled("%s", "\xEA\xB2\x8C\xEC\x9E\x84 \xEB\xA9\x94\xEB\xAA\xA8\xEB\xA6\xAC\xEB\x82\x98 \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\x84 \xEC\x9D\xBD\xEC\xA7\x80 \xEC\x95\x8A\xEC\x95\x84\xEC\x9A\x94. \xEC\x9D\xB4\xEB\xAF\xB8 \xED\x9B\x84\xED\x82\xB9 \xEC\xA4\x91\xEC\x9D\xB8 \xEC\x9E\x85\xEB\xA0\xA5\xEB\xA7\x8C \xEA\xB4\x80\xEC\xB0\xB0\xED\x95\xA9\xEB\x8B\x88\xEB\x8B\xA4."); // 안전 안내
	}
	sherbet::end_card();
	ImGui::Spacing();

	// ── 스프레이 트레이너 ────────────────────────────────────────────────────
	// 사격 방식을 분류하지 않는다 — 무발사 간격으로만 구간을 나누므로 탭/버스트/연발이
	// 저절로 다른 모양(점 하나 / 짧은 궤적 / 긴 궤적)으로 나온다.
	if (ImGui::CollapsingHeader(ICON_FK_CHART_LINE "  \xEC\x8A\xA4\xED\x94\x84\xEB\xA0\x88\xEC\x9D\xB4 \xED\x8A\xB8\xEB\xA0\x88\xEC\x9D\xB4\xEB\x84\x88", ImGuiTreeNodeFlags_DefaultOpen)) // "스프레이 트레이너"
	{
		// 두 토글은 독립이다. 둘 다 끄거나, 하나만 켜거나, 둘 다 켤 수 있다(기본은 둘 다 꺼짐).
		modified |= ImGui::Checkbox("\xED\x99\x94\xEB\xA9\xB4\xEC\x97\x90 \xEC\x8B\xA4\xEC\x8B\x9C\xEA\xB0\x84 \xED\x91\x9C\xEC\x8B\x9C##spray", &_sherbet_spray_live); // "화면에 실시간 표시"
		modified |= ImGui::Checkbox("\xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEC\x97\x90 \xEC\xB0\xA8\xED\x8A\xB8 \xED\x91\x9C\xEC\x8B\x9C##spray", &_sherbet_spray_chart); // "오버레이에 차트 표시"
		// raw 단위는 감도가 사람마다 달라 픽셀로 바꾸는 계수가 필요하다(스펙 §5.1).
		// 차트를 켜 두면 배율은 **표 위에서 휠로** 맞춘다 — 슬라이더가 설정 목록만
		// 길게 만들었다. 차트를 끄고 실시간 표시만 쓰면 휠을 올릴 표가 없으므로,
		// 그때만 슬라이더를 남긴다.
		if (!_sherbet_spray_chart)
			modified |= ImGui::SliderFloat("\xEA\xB6\xA4\xEC\xA0\x81 \xEB\xB0\xB0\xEC\x9C\xA8##spray", &_sherbet_spray_scale, 0.1f, 5.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp); // "궤적 배율"
		modified |= ImGui::SliderInt("\xEA\xB5\xAC\xEA\xB0\x84 \xEB\x82\x98\xEB\x88\x84\xEA\xB8\xB0 \xEA\xB0\x84\xEA\xB2\xA9(ms)##spray", &_sherbet_spray_gap_ms, 50, 2000, "%d", ImGuiSliderFlags_AlwaysClamp); // "구간 나누기 간격(ms)"

		if (_sherbet_spray_chart)
		{
			const std::vector<sherbet::spray::segment> &hist = _sherbet_spray.history();
			const sherbet::spray::segment *const cur = _sherbet_spray.current();
			const bool raw_ok2 = _input != nullptr && _input->raw_mouse_available();

			static int spray_sel = -1;          // 목록에서 고른 구간(history 인덱스). -1 = 최신
			modified |= ImGui::Checkbox("\xEC\xB5\x9C\xEA\xB7\xBC 5\xEA\xB0\x9C \xEA\xB2\xB9\xEC\xB3\x90\xEB\xB3\xB4\xEA\xB8\xB0##spray", &_sherbet_spray_overlay5); // "최근 5개 겹쳐보기"
			ImGui::SameLine();
			if (sherbet::pill_button(ICON_FK_TRASH "  \xEA\xB8\xB0\xEB\xA1\x9D \xEC\xA7\x80\xEC\x9A\xB0\xEA\xB8\xB0", false)) // "기록 지우기"
			{
				_sherbet_spray.clear();
				spray_sel = -1;
			}
			if (spray_sel >= static_cast<int>(hist.size()))
				spray_sel = -1; // 링버퍼가 돌아 선택이 사라졌다

			// 강조해서 보여줄 구간: 고른 것 > 진행 중 > 가장 최근 완료분
			const sherbet::spray::segment *focus = nullptr;
			if (spray_sel >= 0)
				focus = &hist[static_cast<std::size_t>(spray_sel)];
			else if (cur != nullptr)
				focus = cur;
			else if (!hist.empty())
				focus = &hist.back();

			// ── 차트 캔버스 ──
			const ImVec2 c0 = ImGui::GetCursorScreenPos();
			// 창을 아주 좁게 줄이면 남는 폭이 0 이 될 수 있는데, InvisibleButton 은 0 크기를
			// 허용하지 않는다(디버그 빌드에서 단언). 최소 폭을 준다.
			const float cw = ImMax(64.0f, ImGui::GetContentRegionAvail().x);
			const float ch = 220.0f;
			const ImVec2 c1(c0.x + cw, c0.y + ch);

			// ── 표 자체를 마우스로 다룬다 ──
			// 배율 슬라이더를 없앤 자리다. 슬라이더가 설정 목록만 길게 만들고, 정작
			// 보고 싶은 곳은 표 안이었다. 끌어서 옮기고 휠로 키우고 줄인다.
			// ⚠️ InvisibleButton 을 놓기만 하고 아무도 입력을 안 읽으면 자리만 잡을 뿐
			//    아무 일도 안 일어난다(실제로 그 상태로 나갔었다).
			static ImVec2 spray_pan(0.0f, 0.0f);
			const ImGuiIO &imgui_io = ImGui::GetIO();
			ImGui::InvisibleButton("##spray_canvas", ImVec2(cw, ch),
				ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
			// 휠을 우리가 가져간다 — 안 그러면 확대하면서 창까지 같이 스크롤된다.
			ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
			const bool canvas_hovered = ImGui::IsItemHovered();
			if (ImGui::IsItemActive())
			{
				spray_pan.x += imgui_io.MouseDelta.x;
				spray_pan.y += imgui_io.MouseDelta.y;
			}
			if (canvas_hovered && imgui_io.MouseWheel != 0.0f)
			{
				const float old_scale = _sherbet_spray_scale;
				const float ns = ImClamp(old_scale * ImPow(1.15f, imgui_io.MouseWheel), 0.05f, 10.0f);
				if (ns != old_scale)
				{
					// 커서 밑에 있던 지점이 그대로 커서 밑에 남게 원점을 다시 잡는다.
					// 안 그러면 확대할 때마다 보던 곳이 화면 밖으로 달아난다.
					const ImVec2 ctr((c0.x + c1.x) * 0.5f, (c0.y + c1.y) * 0.5f);
					const ImVec2 org_old(ctr.x + spray_pan.x, ctr.y + spray_pan.y);
					const ImVec2 &m = imgui_io.MousePos;
					const float k = ns / old_scale;
					spray_pan.x = (m.x - (m.x - org_old.x) * k) - ctr.x;
					spray_pan.y = (m.y - (m.y - org_old.y) * k) - ctr.y;
					_sherbet_spray_scale = ns;
					modified = true;
				}
			}
			// 더블클릭이면 원위치 — 끌다가 표를 잃어버렸을 때 돌아올 길.
			if (canvas_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			{
				spray_pan = ImVec2(0.0f, 0.0f);
				_sherbet_spray_scale = 1.0f;
				modified = true;
			}

			ImDrawList *const dl = ImGui::GetWindowDrawList();
			const sherbet::theme &ct = sherbet::active_theme();

			// 캔버스 그리기는 sherbet_draw_spray_canvas() 하나로 모았다 — 잠금 미리보기가
			// **같은 함수**를 쓰기 때문이다(미리보기와 실물이 갈라지면 그건 광고가 아니다).
			// 이동을 못 읽는 게임이면 점이 전부 원점에 겹친다 — 구간을 아예 넘기지 않고
			// (배경·격자·십자만 그리게) 그 자리에 안내만 낸다.
			const ImVec2 org = sherbet_draw_spray_canvas(dl, c0, c1, ct, hist,
				raw_ok2 ? focus : nullptr, raw_ok2 && _sherbet_spray_overlay5, _sherbet_spray_scale, spray_pan);
			if (!raw_ok2)
			{
				const ImVec2 tsz = ImGui::CalcTextSize("\xEB\xB0\x9C\xEC\x82\xAC \xEA\xB8\xB0\xEB\xA1\x9D\xEB\xA7\x8C \xED\x91\x9C\xEC\x8B\x9C \xEC\xA4\x91 \xE2\x80\x94 \xEC\x9D\xB4 \xEA\xB2\x8C\xEC\x9E\x84\xEC\x97\x90\xEC\x84\x9C\xEB\x8A\x94 \xEC\x9D\xB4\xEB\x8F\x99\xEC\x9D\x84 \xEC\x9D\xBD\xEC\x9D\x84 \xEC\x88\x98 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94"); // "발사 기록만 표시 중 — 이 게임에서는 이동을 읽을 수 없어요"
				dl->PushClipRect(c0, c1, true);
				dl->AddText(ImVec2(org.x - tsz.x * 0.5f, org.y + 14.0f), sherbet::with_alpha(ct.text_dim, 220),
					"\xEB\xB0\x9C\xEC\x82\xAC \xEA\xB8\xB0\xEB\xA1\x9D\xEB\xA7\x8C \xED\x91\x9C\xEC\x8B\x9C \xEC\xA4\x91 \xE2\x80\x94 \xEC\x9D\xB4 \xEA\xB2\x8C\xEC\x9E\x84\xEC\x97\x90\xEC\x84\x9C\xEB\x8A\x94 \xEC\x9D\xB4\xEB\x8F\x99\xEC\x9D\x84 \xEC\x9D\xBD\xEC\x9D\x84 \xEC\x88\x98 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94");
				dl->PopClipRect();
			}

			// 표를 마우스로 다룰 수 있다는 것을 알려 준다 — 안 적어 두면 아무도 안 끌어 본다.
			ImGui::TextDisabled(ICON_FK_MOUSE_POINTER "  \xEB\x81\x8C\xEC\x96\xB4\xEC\x84\x9C \xEC\x9D\xB4\xEB\x8F\x99 \xC2\xB7 \xED\x9C\xA0\xEB\xA1\x9C \xED\x99\x95\xEB\x8C\x80/\xEC\xB6\x95\xEC\x86\x8C \xC2\xB7 \xEB\x8D\x94\xEB\xB8\x94\xED\x81\xB4\xEB\xA6\xAD\xEC\x9C\xBC\xEB\xA1\x9C \xEC\x9B\x90\xEC\x9C\x84\xEC\xB9\x98 (\xEB\xB0\xB0\xEC\x9C\xA8 %.2f\xEB\xB0\xB0)", _sherbet_spray_scale); // "끌어서 이동 · 휠로 확대/축소 · 더블클릭으로 원위치 (배율 %.2f배)"

			// ── 통계 ──
			if (focus != nullptr && !focus->shots.empty())
			{
				ImGui::Text("\xEB\xB0\x9C\xEC\x88\x98 %d", static_cast<int>(focus->shots.size())); // "발수 %d"
				float iv = 0.0f;
				if (sherbet::spray::avg_interval(*focus, iv) && iv > 0.0f)
				{
					ImGui::SameLine();
					ImGui::Text("\xED\x8F\x89\xEA\xB7\xA0 %.0f RPM", 60.0f / iv); // "평균 %.0f RPM"
				}
			}
			// 종료 지점 편차 — 최근 5구간의 마지막 점들이 그 중심에서 떨어진 평균 거리(스펙 §5.2).
			// 배율을 적용해 화면 픽셀로 보여준다. 구간이 2개 미만이면 아예 표시하지 않는다.
			float spread = 0.0f;
			if (raw_ok2 && sherbet::spray::end_spread(hist, 5, spread))
			{
				ImGui::SameLine();
				ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ct.accent), "\xEC\xA2\x85\xEB\xA3\x8C \xEC\xA7\x80\xEC\xA0\x90 \xED\x8E\xB8\xEC\xB0\xA8 %.1fpx", spread * _sherbet_spray_scale); // "종료 지점 편차 %.1fpx"
			}
			else if (raw_ok2)
			{
				ImGui::TextDisabled("%s", "\xEA\xB5\xAC\xEA\xB0\x84\xEC\x9D\xB4 2\xEA\xB0\x9C \xEC\x9D\xB4\xEC\x83\x81\xEC\x9D\xB4\xEC\x96\xB4\xEC\x95\xBC \xED\x8E\xB8\xEC\xB0\xA8\xEA\xB0\x80 \xEB\x82\x98\xEC\x99\x80\xEC\x9A\x94"); // "구간이 2개 이상이어야 편차가 나와요"
			}

			// ── 구간 목록 (최근이 위) ──
			ImGui::Spacing();
			ImGui::TextDisabled("%s", "\xEA\xB5\xAC\xEA\xB0\x84 \xEB\xAA\xA9\xEB\xA1\x9D (\xEC\xB5\x9C\xEA\xB7\xBC\xEC\x9D\xB4 \xEC\x9C\x84)"); // "구간 목록 (최근이 위)"
			if (hist.empty() && cur == nullptr)
			{
				ImGui::TextDisabled("%s", "\xEC\x95\x84\xEC\xA7\x81 \xEA\xB8\xB0\xEB\xA1\x9D\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEB\xA5\xBC \xEB\x8B\xAB\xEA\xB3\xA0 \xED\x95\x9C \xEB\xB2\x88 \xEC\x8F\xB4 \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94"); // "아직 기록이 없어요 — 오버레이를 닫고 한 번 쏴 보세요"
			}
			else
			{
				if (cur != nullptr)
					ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ct.accent2), ICON_FK_CIRCLE "  \xEC\xA7\x84\xED\x96\x89 \xEC\xA4\x91 \xC2\xB7 %d\xEB\xB0\x9C", static_cast<int>(cur->shots.size())); // "진행 중 · %d발"
				// 최신이 #1 — 링버퍼가 돌아도 "방금 쏜 것"의 번호가 바뀌지 않는다.
				for (std::size_t i = hist.size(), n = 1; i > 0; --i, ++n)
				{
					const sherbet::spray::segment &s = hist[i - 1];
					const int idx = static_cast<int>(i - 1);
					char label[96];
					float iv = 0.0f;
					if (sherbet::spray::avg_interval(s, iv))
						snprintf(label, sizeof(label), "#%d \xC2\xB7 %d\xEB\xB0\x9C \xC2\xB7 %.0fms \xEA\xB0\x84\xEA\xB2\xA9##sprayseg%d", static_cast<int>(n), static_cast<int>(s.shots.size()), iv * 1000.0f, idx); // "#%d · %d발 · %.0fms 간격"
					else
						snprintf(label, sizeof(label), "#%d \xC2\xB7 %d\xEB\xB0\x9C##sprayseg%d", static_cast<int>(n), static_cast<int>(s.shots.size()), idx); // "#%d · %d발"
					if (ImGui::Selectable(label, spray_sel == idx))
						spray_sel = (spray_sel == idx) ? -1 : idx; // 다시 누르면 선택 해제
				}
				ImGui::TextDisabled("%s", "\xED\x81\xB4\xEB\xA6\xAD\xED\x95\x98\xEB\xA9\xB4 \xEA\xB7\xB8 \xEA\xB5\xAC\xEA\xB0\x84\xEB\xA7\x8C \xEC\xA7\x84\xED\x95\x98\xEA\xB2\x8C \xEB\xB3\xB4\xEC\x97\xAC\xEC\x9A\x94"); // "클릭하면 그 구간만 진하게 보여요"
			}
		}
		ImGui::Spacing();
	}

	return modified;
}

// SHERBET: 「에임」 탭 — 입력 진단 + 커스텀 조준점(설정 탭에서 이전).
// 이 탭은 게임 메모리도 화면 픽셀도 읽지 않는다. 리쉐이드가 이미 후킹 중인 입력을 볼 뿐이다.
// SHERBET: 에임 탭 맨 위 [색 바꾸기](발로란트) → 아래 색 칸을 펼쳐 화면에 데려온다(그 프레임 한 번).
static bool s_sherbet_xh_jump_color = false;

void reshade::runtime::draw_gui_aim()
{
	ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.6f);
	ImGui::TextUnformatted(ICON_FK_CROSSHAIRS "  \xEC\x97\x90\xEC\x9E\x84"); // "에임"
	ImGui::PopFont();
	ImGui::Spacing();

	bool modified = false;

	// ── 조준점 모드 ──────────────────────────────────────────────────────────
	// 클래식(점/십자/원/이미지)과 발로란트는 **저장이 완전히 별개**다(설계 §1.6):
	// 기존 ini 키 SHERBET/Crosshair* 는 그대로 두고 새 설정은 SHERBET/Val* 로 간다.
	// 그래서 업데이트해도 쓰던 조준점이 그대로 나오고, 언제든 되돌릴 수 있다.
	// UI 에서만 3지 선택으로 묶는다 — 둘 다 켜면 조준점이 두 개 겹쳐 보이기 때문이다.
	{
		int xh_mode = _sherbet_val_on ? 2 : (_sherbet_crosshair_on ? 1 : 0);
		const int xh_mode_prev = xh_mode;
		ImGui::TextUnformatted(ICON_FK_CROSSHAIRS "  " "\xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90" /* 조준점 */);
		ImGui::SameLine();
		ImGui::RadioButton("\xEB\x81\x84\xEA\xB8\xB0" /* 끄기 */ "##xhmode", &xh_mode, 0);
		ImGui::SameLine();
		ImGui::RadioButton("\xED\x81\xB4\xEB\x9E\x98\xEC\x8B\x9D" /* 클래식 */ "##xhmode", &xh_mode, 1);
		ImGui::SameLine();
		ImGui::RadioButton("\xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8" /* 발로란트 */ "##xhmode", &xh_mode, 2);
		if (xh_mode != xh_mode_prev)
		{
			_sherbet_crosshair_on = (xh_mode == 1);
			_sherbet_val_on = (xh_mode == 2);
			if (xh_mode != 0)
				_sherbet_xh_last_mode = xh_mode; // 단축키로 다시 켤 때 이 모드로
			modified = true;
		}
		ImGui::TextDisabled("%s", "\xEB\x91\x90 \xEB\xAA\xA8\xEB\x93\x9C\xEC\x9D\x98 \xEC\x84\xA4\xEC\xA0\x95\xEC\x9D\x80 \xEB\x94\xB0\xEB\xA1\x9C \xEC\xA0\x80\xEC\x9E\xA5\xEB\x8F\xBC\xEC\x9A\x94 \xE2\x80\x94 \xEB\xB0\x94\xEA\xBF\x94\xEB\x8F\x84 \xEC\x9B\x90\xEB\x9E\x98 \xEC\x84\xA4\xEC\xA0\x95\xEC\x9D\xB4 \xEC\x82\xAC\xEB\x9D\xBC\xEC\xA7\x80\xEC\xA7\x80 \xEC\x95\x8A\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4" /* 두 모드의 설정은 따로 저장돼요 — 바꿔도 원래 설정이 사라지지 않습니다 */);
		// SHERBET: 끄기·색·위치를 탭 맨 위에서 바로(티켓 사용법·조준점 9건 — 스프레이 트레이너 밑까지 내려야 보였다).
		// 클래식은 아래 편집기와 같은 값을 여기서 바로 고친다. 발로란트 색은 공유 코드와 묶여 있어 아래 칸으로 데려간다.
		if (xh_mode == 1)
		{
			if (_sherbet_crosshair_builtin != 0)
				modified |= ImGui::ColorEdit4("\xEC\x83\x89\xEC\x83\x81##xhquick", _sherbet_crosshair_col, ImGuiColorEditFlags_AlphaBar); // "색상"
			modified |= ImGui::SliderFloat2("\xEC\x9C\x84\xEC\xB9\x98 X/Y##xhquick", _sherbet_crosshair_off, -400.0f, 400.0f, "%.0f"); // "위치 X/Y"
		}
		else if (xh_mode == 2)
		{
			if (sherbet::pill_button(ICON_FK_TINT "  \xEC\x83\x89 \xEB\xB0\x94\xEA\xBE\xB8\xEA\xB8\xB0##xhquick", false)) // "색 바꾸기"
				s_sherbet_xh_jump_color = true;
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("%s", "\xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\x80 \xED\x99\x94\xEB\xA9\xB4 \xEC\xA0\x95\xEA\xB0\x80\xEC\x9A\xB4\xEB\x8D\xB0\xEC\x97\x90 \xEA\xB7\xB8\xEB\xA0\xA4\xEC\xA0\xB8\xEC\x9A\x94"); // "발로란트 조준점은 화면 정가운데에 그려져요"
		}
		// (안티치트 경고문 삭제 — 사용자 결정 2026-07-31: FiveM 은 커스텀 조준점 소프트웨어를
		//  허용하므로 겁주는 문구가 오히려 상품 신뢰를 깎는다. 되살리지 말 것.)
	}
	ImGui::Spacing();

	// ── 스프레이 트레이너 (유료 기능 'spray') ────────────────────────────────
	// ⚠️ 이 탭의 나머지 — 커스텀 조준점 편집기와 「마켓에서 조준점 고르기」 — 는 **무료**다.
	//    잠그는 것은 스프레이 트레이너 구획(입력 진단 + 궤적 차트) 하나뿐이다.
	// 잠겨 있으면 감추는 대신 판매 카드를 그린다 — 안 보이는 기능은 한 개도 안 팔린다.
	if (sherbet_feature_unlocked("spray"))
	{
		modified |= draw_gui_spray_trainer();
	}
	else if (const sherbet::paid::feature *const spray_f = sherbet::paid::find("spray"))
	{
		sherbet_draw_spray_lock_card(*spray_f);
	}

	// ── 화면 이동 추정 (실험) ────────────────────────────────────────────────
	// 스프레이 트레이너는 "내 손이 어떻게 움직였나"만 보여준다. **기준**이 되는 게임의
	// 실제 반동을 알려면 화면이 얼마나 밀렸는지가 필요하다:
	//     화면 이동 = 게임 반동 + 내 마우스 이동   →   반동 = 화면 − 마우스
	// ⚠️ 이 기능만 **화면 픽셀을 읽는다**(스프레이 트레이너는 읽지 않는다).
	//    그래서 기본이 꺼짐이고, 꺼져 있으면 리드백도 계산도 전혀 일어나지 않는다.
	//    쓸 만한지 판정하기 위한 실험이며, 결과를 보고 정식 기능 여부를 정한다.
	if (ImGui::CollapsingHeader(ICON_FK_FLASK "  \xED\x99\x94\xEB\xA9\xB4 \xEC\x9D\xB4\xEB\x8F\x99 \xEC\xB6\x94\xEC\xA0\x95 (\xEC\x8B\xA4\xED\x97\x98)")) // "화면 이동 추정 (실험)"
	{
		const sherbet::theme &mt = sherbet::active_theme();

		if (ImGui::Checkbox("\xEC\xBC\x9C\xEA\xB8\xB0 \xE2\x80\x94 \xEC\x9D\xB4 \xEA\xB8\xB0\xEB\x8A\xA5\xEB\xA7\x8C \xED\x99\x94\xEB\xA9\xB4 \xED\x94\xBD\xEC\x85\x80\xEC\x9D\x84 \xEC\x9D\xBD\xEC\x96\xB4\xEC\x9A\x94##motion", &_sherbet_motion_on)) // "켜기 — 이 기능만 화면 픽셀을 읽어요"
		{
			modified = true;
			// 확정 실패 상태(포맷 미지원·리소스 실패)는 다시 켤 때 한 번 더 시도하게 푼다.
			// 안 그러면 해상도만 바꾸고 다시 켠 사용자가 영영 같은 에러를 본다.
			_sherbet_motion_state = 0;
		}
		sherbet_hint("\xED\x99\x94\xEB\xA9\xB4 \xEA\xB0\x80\xEC\x9A\xB4\xEB\x8D\xB0\xEB\xA5\xBC \xEC\xA1\xB0\xEA\xB8\x88 \xEB\x96\xBC\xEC\x96\xB4 CPU \xEB\xA1\x9C \xEA\xB0\x80\xEC\xA0\xB8\xEC\x99\x80, \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\x82\xAC\xEC\x9D\xB4\xEC\x97\x90 \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\xB4 \xEC\x96\xBC\xEB\xA7\x88\xEB\x82\x98 \xEB\xB0\x80\xEB\xA0\xB8\xEB\x8A\x94\xEC\xA7\x80 \xEC\x9E\xBD\xEB\x8B\x88\xEB\x8B\xA4. \xEB\x81\x84\xEB\xA9\xB4 \xEB\xB3\xB5\xEC\x82\xAC\xEB\x8F\x84 \xEA\xB3\x84\xEC\x82\xB0\xEB\x8F\x84 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94."); // 설명

		if (_sherbet_motion_on)
		{
			modified |= ImGui::Checkbox("\xED\x99\x94\xEB\xA9\xB4\xEC\x97\x90 \xEC\x88\xAB\xEC\x9E\x90\xED\x8C\x90 \xED\x91\x9C\xEC\x8B\x9C##motion", &_sherbet_motion_hud); // "화면에 숫자판 표시"
			// 엔진의 입력 지연 때문에 '화면이 밀린 프레임'과 '그 마우스 입력이 들어온 프레임'이
			// 한 칸쯤 어긋난다. 마우스만 움직였을 때 반동이 0 에 가장 가까운 값이 정답이다.
			modified |= ImGui::SliderInt("\xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4 \xEC\xA0\x95\xEB\xA0\xAC \xEB\xB3\xB4\xEC\xA0\x95(\xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84)##motion", &_sherbet_motion_lag, -2, 1, "%d", ImGuiSliderFlags_AlwaysClamp); // "마우스 정렬 보정(프레임)"

			// ── 상태 ──
			if (_sherbet_motion_state == 2)
				ImGui::TextColored(sherbet::status_color(sherbet::status::bad), "%s", ICON_FK_CANCEL "  \xEC\x9D\xB4 \xEA\xB2\x8C\xEC\x9E\x84\xEC\x9D\x98 \xEB\xB0\xB1\xEB\xB2\x84\xED\x8D\xBC \xED\x98\x95\xEC\x8B\x9D\xEC\x9D\x80 \xEC\x95\x84\xEC\xA7\x81 \xEC\x9D\xBD\xEC\x9D\x84 \xEC\x88\x98 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94 (8\xEB\xB9\x84\xED\x8A\xB8/10\xEB\xB9\x84\xED\x8A\xB8 \xEC\x83\x89\xEC\x83\x81\xEB\xA7\x8C \xEC\xA7\x80\xEC\x9B\x90)"); // 포맷 미지원
			else if (_sherbet_motion_state == 3)
				ImGui::TextColored(sherbet::status_color(sherbet::status::bad), "%s", ICON_FK_CANCEL "  \xEB\xA6\xAC\xEB\x93\x9C\xEB\xB0\xB1 \xED\x85\x8D\xEC\x8A\xA4\xEC\xB2\x98\xEB\xA5\xBC \xEB\xA7\x8C\xEB\x93\xA4\xEC\xA7\x80 \xEB\xAA\xBB\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\x9D\xB4 \xEA\xB2\x8C\xEC\x9E\x84\xEC\x97\x90\xEC\x84\x9C\xEB\x8A\x94 \xED\x99\x94\xEB\xA9\xB4 \xEC\x9D\xB4\xEB\x8F\x99\xEC\x9D\x84 \xEC\x9E\xB4 \xEC\x88\x98 \xEC\x97\x86\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4"); // 리소스 실패
			else if (_sherbet_motion_state == 0)
				// ⚠️ 캡처 지점이 render_effects() 안이라 **이펙트가 실제로 도는 프레임**에서만 뜬다
				//    (반반 비교 스냅샷과 같은 자리다). 이펙트를 전부 끈 상태로는 한 장도 못 받는다.
				ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s", ICON_FK_WARNING "  \xEC\x95\x84\xEC\xA7\x81 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xEC\x9D\x84 \xEB\xAA\xBB \xEB\xB0\x9B\xEC\x95\x98\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEB\xA5\xBC \xEB\x8B\xAB\xEA\xB3\xA0, \xED\x9A\xA8\xEA\xB3\xBC\xEA\xB0\x80 \xEC\xBC\x9C\xEC\xA0\xB8 \xEC\x9E\x88\xEB\x8A\x94 \xEC\x83\x81\xED\x83\x9C\xEC\x97\xAC\xEC\x95\xBC \xEC\x9E\xBD\xEB\x8B\x88\xEB\x8B\xA4"); // 아직 프레임 없음
			else
				ImGui::TextDisabled("\xED\x81\xAC\xEB\xA1\xAD %ux%u \xC2\xB7 CPU %.2fms/\xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xC2\xB7 \xEC\xB6\x94\xEC\xA0\x95 %u\xED\x9A\x8C", _sherbet_motion_w, _sherbet_motion_h, _sherbet_motion_cpu_ms, _sherbet_motion_samples); // "크롭 … · CPU … · 추정 …회"

			ImGui::TextDisabled("%s", "\xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEB\xA5\xBC \xEC\x97\xAC\xEB\x8A\x94 \xEB\x8F\x99\xEC\x95\x88\xEC\x9D\x80 \xEC\x9E\xAC\xEC\xA7\x80 \xEC\x95\x8A\xEC\x95\x84\xEC\x9A\x94 (\xEA\xB2\x8C\xEC\x9E\x84\xEC\x9D\xB4 \xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4\xEB\xA5\xBC \xEB\xAA\xBB \xEB\xB0\x9B\xEC\x95\x84 \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\xB4 \xEB\xA9\x88\xEC\xB6\x94\xEB\xAF\x80\xEB\xA1\x9C)"); // 기록 정지 조건
			ImGui::Spacing();

			// ── 마지막 값 ──
			// (오버레이가 열려 있는 동안은 측정이 멈추므로, 이 값은 '오버레이를 열기 직전'
			//  프레임이다. 실시간으로 보려면 위의 숫자판을 켜고 오버레이를 닫는다)
			if (_sherbet_motion.count() > 0)
			{
				const sherbet::motion::sample &s = _sherbet_motion.last();
				// ⚠️ 값 열은 **폰트 상대값**이어야 한다(sherbet_stat_row 와 같은 규약).
				//    SameLine(offset) 은 커서를 window->Pos.x + offset 으로 절대 이동시키고
				//    직전 아이템 끝으로 클램프하지 않는다 — 고정 110px 이었을 땐 폰트 21 부터
				//    값이 라벨 **위에 겹쳐** 찍혔다(폰트 슬라이더 상한이 32 라 도달 가능하다).
				const float mv_col = _imgui_context->Style.WindowPadding.x + 7.0f * ImGui::GetFontSize();
				ImGui::Text("%s", "\xED\x99\x94\xEB\xA9\xB4"); // "화면"
				ImGui::SameLine(mv_col);
				ImGui::Text("dx %+7.2f   dy %+7.2f", s.screen_dx, s.screen_dy);
				ImGui::Text("%s", "\xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4"); // "마우스"
				ImGui::SameLine(mv_col);
				ImGui::Text("dx %+7.2f   dy %+7.2f", s.mouse_dx, s.mouse_dy);
				ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(mt.accent), "%s", "\xEB\xB0\x98\xEB\x8F\x99"); // "반동"
				ImGui::SameLine(mv_col);
				ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(mt.accent), "dx %+7.2f   dy %+7.2f", s.recoil_dx(), s.recoil_dy());
				ImGui::Text("%s", "\xEC\x8B\xA0\xEB\xA2\xB0\xEB\x8F\x84"); // "신뢰도"
				ImGui::SameLine(mv_col);
				ImGui::Text("x %3.0f%%   y %3.0f%%", s.conf_x * 100.0f, s.conf_y * 100.0f);
			}

			// ── 롤링 히스토리 ──
			// 검증 3단계(쏘기)는 오버레이를 닫고 해야 하므로, 라이브로 잡는 대신 여기 남는다.
			const int total = _sherbet_motion.count();
			const ImVec2 m0 = ImGui::GetCursorScreenPos();
			const float mw = ImMax(64.0f, ImGui::GetContentRegionAvail().x);
			const float mh = 170.0f;
			const ImVec2 m1(m0.x + mw, m0.y + mh);
			ImGui::InvisibleButton("##motion_canvas", ImVec2(mw, mh));
			ImDrawList *const mdl = ImGui::GetWindowDrawList();
			mdl->AddRectFilled(m0, m1, sherbet::with_alpha(mt.bg1, 220), 12.0f);
			mdl->PushClipRect(m0, m1, true);
			{
				const float mid = (m0.y + m1.y) * 0.5f;
				mdl->AddLine(ImVec2(m0.x, mid), ImVec2(m1.x, mid), sherbet::with_alpha(mt.border, 140));

				if (total < 2)
				{
					mdl->AddText(ImVec2(m0.x + 14.0f, mid - 8.0f), sherbet::with_alpha(mt.text_dim, 220),
						"\xEA\xB8\xB0\xEB\xA1\x9D\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94. \xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEB\xA5\xBC \xEB\x8B\xAB\xEA\xB3\xA0 \xEC\x9E\xA0\xEA\xB9\x90 \xEC\x9B\x80\xEC\xA7\x81\xEC\x9D\xB4\xEA\xB1\xB0\xEB\x82\x98 \xEC\x8F\x9C \xEB\x92\xA4 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x97\xB4\xEC\x96\xB4\xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94."); // "기록이 없어요…"
				}
				else
				{
					// 세로 축 자동 배율. 하한을 두어 잡음만 있을 때 화면이 꽉 차 보이지 않게 한다.
					float peak = 6.0f;
					for (int i = 0; i < total; ++i)
					{
						const sherbet::motion::sample &s = _sherbet_motion.at(i);
						peak = ImMax(peak, ImMax(std::abs(s.screen_dy), ImMax(std::abs(s.mouse_dy), std::abs(s.recoil_dy()))));
					}
					const float sy = (mh * 0.5f - 14.0f) / peak;
					const float step = mw / static_cast<float>(total > 1 ? total - 1 : 1);
					// dy 는 마우스 규약(아래가 +)이고 화면 좌표도 아래가 + 라, 그대로 더하면
					// **위로 튄 반동이 그래프에서도 위로** 나온다. 부호를 또 뒤집지 않는다.
					auto py = [&](float v) { return mid + v * sy; };

					// 마우스(흐리게) → 화면(테마색) → 반동(흰색) 순으로 겹쳐 그린다.
					for (int i = 1; i < total; ++i)
					{
						const sherbet::motion::sample &a = _sherbet_motion.at(i - 1);
						const sherbet::motion::sample &b = _sherbet_motion.at(i);
						const float xa = m0.x + step * static_cast<float>(i - 1), xb = m0.x + step * static_cast<float>(i);
						mdl->AddLine(ImVec2(xa, py(a.mouse_dy)), ImVec2(xb, py(b.mouse_dy)), sherbet::with_alpha(mt.text_dim, 150), 1.0f);
					}
					for (int i = 1; i < total; ++i)
					{
						const sherbet::motion::sample &a = _sherbet_motion.at(i - 1);
						const sherbet::motion::sample &b = _sherbet_motion.at(i);
						const float xa = m0.x + step * static_cast<float>(i - 1), xb = m0.x + step * static_cast<float>(i);
						// 신뢰도가 낮은 구간은 회색 — 숫자가 아니라 쓰레기라는 표시다.
						const bool ok = ImMin(a.conf_y, b.conf_y) > 0.25f;
						mdl->AddLine(ImVec2(xa, py(a.screen_dy)), ImVec2(xb, py(b.screen_dy)),
							ok ? sherbet::with_alpha(mt.accent, 200) : IM_COL32(130, 130, 130, 110), ok ? 1.6f : 1.0f);
						mdl->AddLine(ImVec2(xa, py(a.recoil_dy())), ImVec2(xb, py(b.recoil_dy())),
							ok ? IM_COL32(255, 255, 255, 235) : IM_COL32(130, 130, 130, 90), ok ? 2.0f : 1.0f);
					}
					// 바닥에 신뢰도 막대 — 어느 구간이 쓰레기인지 한눈에 보인다.
					for (int i = 0; i < total; ++i)
					{
						const float c = ImClamp(_sherbet_motion.at(i).conf_y, 0.0f, 1.0f);
						const float x = m0.x + step * static_cast<float>(i);
						mdl->AddLine(ImVec2(x, m1.y - 2.0f), ImVec2(x, m1.y - 2.0f - c * 12.0f),
							IM_COL32(static_cast<int>(255 * (1.0f - c)), static_cast<int>(200 * c + 40), 60, 200), ImMax(1.0f, step));
					}

					char cap[64];
					snprintf(cap, sizeof(cap), "\xC2\xB1%.0fpx", peak); // "±…px" — 세로 축 배율
					mdl->AddText(ImVec2(m0.x + 8.0f, m0.y + 6.0f), sherbet::with_alpha(mt.text_dim, 200), cap);
				}
			}
			mdl->PopClipRect();

			// 위로 튄 최대값 — 검증 3단계에서 "튀었나"를 숫자 하나로 답한다.
			float up_max = 0.0f;
			for (int i = 0; i < total; ++i)
			{
				const sherbet::motion::sample &s = _sherbet_motion.at(i);
				if (s.conf_y > 0.25f && -s.recoil_dy() > up_max)
					up_max = -s.recoil_dy();
			}
			ImGui::Text("%s", "\xEC\x9C\x84\xEB\xA1\x9C \xED\x8A\x84 \xEC\xB5\x9C\xEB\x8C\x80\xEA\xB0\x92"); // "위로 튄 최대값"
			// 이 라벨은 6자라 값 열이 더 오른쪽이다. 위와 같은 이유로 폰트 상대값을 쓴다.
			ImGui::SameLine(_imgui_context->Style.WindowPadding.x + 9.0f * ImGui::GetFontSize());
			if (up_max > 0.0f)
				ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(mt.accent), "%.1f px", up_max);
			else
				ImGui::TextDisabled("%s", "\xEC\x97\x86\xEC\x9D\x8C"); // "없음"

			if (sherbet::pill_button(ICON_FK_TRASH "  \xEA\xB8\xB0\xEB\xA1\x9D \xEC\xA7\x80\xEC\x9A\xB0\xEA\xB8\xB0##motion", false)) // "기록 지우기"
			{
				_sherbet_motion.reset();
				_sherbet_motion_samples = 0;
			}

			ImGui::Spacing();
			ImGui::TextDisabled("%s", "\xED\x99\x95\xEC\x9D\xB8\xED\x95\x98\xEB\x8A\x94 \xEB\xB2\x95 \xE2\x80\x94 \xEC\x85\x8B \xEB\x8B\xA4 \xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEB\xA5\xBC \xEB\x8B\xAB\xEC\x9D\x80 \xEC\xB1\x84\xEB\xA1\x9C \xED\x95\x98\xEA\xB3\xA0, \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x97\xB4\xEC\x96\xB4\xEC\x84\x9C \xEC\x95\x84\xEB\x9E\x98 \xEA\xB7\xB8\xEB\x9E\x98\xED\x94\x84\xEB\xA5\xBC \xEB\xB4\x85\xEB\x8B\x88\xEB\x8B\xA4"); // 안내
			ImGui::BulletText("%s", "\xEA\xB0\x80\xEB\xA7\x8C\xED\x9E\x88 \xEC\x9E\x88\xEA\xB8\xB0 - \xED\x99\x94\xEB\xA9\xB4\xC2\xB7\xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4 \xEB\x91\x98 \xEB\x8B\xA4 0 \xEA\xB7\xBC\xEC\xB2\x98\xEC\x97\x90 \xEB\xB6\x99\xEC\x96\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x95\xBC \xED\x95\xB4\xEC\x9A\x94"); // ①
			ImGui::BulletText("%s", "\xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4\xEB\xA7\x8C \xEC\x9B\x80\xEC\xA7\x81\xEC\x9D\xB4\xEA\xB8\xB0 - \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\xB4 \xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4\xEC\x99\x80 \xEA\xB0\x99\xEC\x9D\x80 \xEB\xB0\xA9\xED\x96\xA5\xC2\xB7\xEB\xB9\x84\xEC\x8A\xB7\xED\x95\x9C \xED\x81\xAC\xEA\xB8\xB0\xEB\xA1\x9C \xEB\x94\xB0\xEB\x9D\xBC\xEA\xB0\x80\xEC\x95\xBC \xED\x95\xB4\xEC\x9A\x94"); // ②
			ImGui::BulletText("%s", "\xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4 \xEA\xB3\xA0\xEC\xA0\x95\xED\x95\x98\xEA\xB3\xA0 \xEC\x8F\x98\xEA\xB8\xB0 - \xED\x95\x9C \xEB\xB0\x9C\xEB\xA7\x88\xEB\x8B\xA4 \xEB\xB0\x98\xEB\x8F\x99\xEC\x9D\xB4 \xEC\x9C\x84\xEB\xA1\x9C \xED\x8A\x80\xEC\x96\xB4\xEC\x95\xBC \xED\x95\xB4\xEC\x9A\x94 (\xEC\x9D\xB4\xEA\xB2\x8C \xEA\xB2\x8C\xEC\x9E\x84\xEC\x9D\x98 \xEC\x8B\xA4\xEC\xA0\x9C \xEB\xB0\x98\xEB\x8F\x99)"); // ③
			ImGui::TextDisabled("%s", "\xED\x9A\x8C\xEC\x83\x89 \xEA\xB5\xAC\xEA\xB0\x84\xEC\x9D\x80 \xEC\x8B\xA0\xEB\xA2\xB0\xEB\x8F\x84\xEA\xB0\x80 \xEB\x82\xAE\xEC\x9D\x80 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94 \xE2\x80\x94 \xEC\x88\xAB\xEC\x9E\x90\xEA\xB0\x80 \xEC\x95\x84\xEB\x8B\x88\xEB\x9D\xBC \xEC\x93\xB0\xEB\xA0\x88\xEA\xB8\xB0\xEB\xA1\x9C \xEB\xB4\x90\xEC\x95\xBC \xED\x95\xA9\xEB\x8B\x88\xEB\x8B\xA4"); // 신뢰도 안내
		}
		ImGui::Spacing();
	}


	// ── 조준점 켜기/끄기 단축키 ──────────────────────────────────────────────
	// 판매자 요청: 게임 중에 메뉴를 안 열고 조준점만 숨겼다 다시 켠다(효과는 건드리지 않는다).
	// 다시 켜면 마지막에 쓰던 모드(클래식/발로란트)로 돌아온다.
	// 실제 처리는 runtime.cpp 의 sherbet_handle_hotkeys() — 메뉴가 닫혀 있어도 매 프레임 돈다.
	if (_input != nullptr)
	{
		sherbet::begin_card("##xh_hotkey");
		{
			ImGui::TextUnformatted(ICON_FK_CROSSHAIRS "  " "\xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEC\xBC\x9C\xEA\xB8\xB0/\xEB\x81\x84\xEA\xB8\xB0 \xEB\x8B\xA8\xEC\xB6\x95\xED\x82\xA4" /* 조준점 켜기/끄기 단축키 */);
			ImGui::Spacing();
			if (sherbet_hotkey_box("##xh_key", _sherbet_xh_key, *_input, ImMax(220.0f, 12.0f * ImGui::GetFontSize())))
				modified = true;
			ImGui::SameLine();
			const bool xh_any = _sherbet_val_on || _sherbet_crosshair_on;
			ImGui::TextColored(sherbet::status_color(xh_any ? sherbet::status::good : sherbet::status::warn), "%s",
				_sherbet_val_on ? "\xEC\xA7\x80\xEA\xB8\x88: \xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90" /* 지금: 발로란트 조준점 */
				: _sherbet_crosshair_on ? "\xEC\xA7\x80\xEA\xB8\x88: \xED\x81\xB4\xEB\x9E\x98\xEC\x8B\x9D \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90" /* 지금: 클래식 조준점 */
				: "\xEC\xA7\x80\xEA\xB8\x88: \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEA\xBA\xBC\xEC\xA7\x90" /* 지금: 조준점 꺼짐 */);
			sherbet_hint("\xEB\xA9\x94\xEB\x89\xB4\xEB\xA5\xBC \xEC\x97\xB4\xEC\xA7\x80 \xEC\x95\x8A\xEA\xB3\xA0 \xEA\xB2\x8C\xEC\x9E\x84 \xEC\xA4\x91\xEC\x97\x90 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\x84 \xEC\x88\xA8\xEA\xB2\xBC\xEB\x8B\xA4\xEA\xB0\x80 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\xBC\x9C\xEC\x9A\x94. \xEB\x8B\xA4\xEC\x8B\x9C \xEC\xBC\x9C\xEB\xA9\xB4 \xEB\xA7\x88\xEC\xA7\x80\xEB\xA7\x89\xEC\x97\x90 \xEC\x93\xB0\xEB\x8D\x98 \xEB\xAA\xA8\xEB\x93\x9C(\xED\x81\xB4\xEB\x9E\x98\xEC\x8B\x9D/\xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8)\xEB\xA1\x9C \xEB\x8F\x8C\xEC\x95\x84\xEC\x99\x80\xEC\x9A\x94." /* 메뉴를 열지 않고 게임 중에 조준점을 숨겼다가 다시 켜요. 다시 켜면 마지막에 쓰던 모드(클래식/발로란트)로 돌아와요. */);
		}
		sherbet::end_card();
		ImGui::Spacing();
	}

	// ── 발로란트 조준점 ──────────────────────────────────────────────────────
	if (s_sherbet_xh_jump_color)
		ImGui::SetNextItemOpen(true); // 맨 위 [색 바꾸기] — 접어 뒀어도 펼친다
	if (ImGui::CollapsingHeader(ICON_FK_SLIDERS "  " "\xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90" /* 발로란트 조준점 */, ImGuiTreeNodeFlags_DefaultOpen))
	{
		namespace xhr = sherbet::crosshair;
		xhr::layer &VL = _sherbet_val_profile.primary;
		bool val_changed = false; // 프로필이 바뀌었나 → 공유 코드 재생성

		// 공유 코드 입력 상자는 **가져오기 대기실**이다. 여기서 타이핑해도 조준점은
		// 안 바뀌고, [가져오기] 를 눌러야 적용된다. 적용/변경 후에는 Sherbet 이 이해한
		// 코드로 다시 채워 준다(= 무엇이 해석됐는지 눈으로 확인할 수 있다).
		static char val_code_buf[1024] = "0";
		static bool val_code_fresh = false;
		static int val_msg_kind = 0;       // 0=없음 1=성공 2=실패 3=경고
		static float val_msg_timer = 0.0f; // 없으면 메시지가 영영 안 사라진다(아래 주석 참고)
		static std::string val_msg;

		// _sherbet_val_code_dirty 는 마켓에서 조준점을 적용했다는 신호다. 이걸 안 보면
		// 두 탭이 서로 다른 코드를 보여 주고, 그 상태에서 [코드 복사]를 누르면 화면에
		// 그려지는 것과 다른 코드가 복사된다.
		if (!val_code_fresh || _sherbet_val_code_dirty)
		{
			val_code_fresh = true;
			_sherbet_val_code_dirty = false;
			const size_t n = _sherbet_val_code.size() < sizeof(val_code_buf) - 1 ? _sherbet_val_code.size() : sizeof(val_code_buf) - 1;
			std::memcpy(val_code_buf, _sherbet_val_code.c_str(), n);
			val_code_buf[n] = '\0';
		}

		// ── 공유 코드 (이 기능의 존재 이유다. 맨 위에 크게 둔다) ──────────────
		sherbet::begin_card("##val_code");
		{
			ImGui::TextUnformatted(ICON_FK_DOWNLOAD "  " "\xEA\xB3\xB5\xEC\x9C\xA0 \xEC\xBD\x94\xEB\x93\x9C" /* 공유 코드 */);
			ImGui::TextDisabled("%s", "\xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8\xEC\x97\x90\xEC\x84\x9C \xEC\x93\xB0\xEB\x8D\x98 \xEC\xBD\x94\xEB\x93\x9C\xEB\xA5\xBC \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C \xEB\xB6\x99\xEC\x97\xAC\xEB\x84\xA3\xEC\x9C\xBC\xEC\x84\xB8\xEC\x9A\x94" /* 발로란트에서 쓰던 코드를 그대로 붙여넣으세요 */);
			ImGui::Spacing();

			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputText("##val_code_box", val_code_buf, sizeof(val_code_buf));

			if (ImGui::Button(ICON_FK_DOWNLOAD "  " "\xEC\xBD\x94\xEB\x93\x9C \xEA\xB0\x80\xEC\xA0\xB8\xEC\x98\xA4\xEA\xB8\xB0" /* 코드 가져오기 */))
			{
				xhr::profile tmp;
				const xhr::parse_report rep = xhr::parse_code(val_code_buf, tmp);
				if (rep.ok())
				{
					// 성공했을 때만 갈아 끼운다. 실패 시 parse_code 는 tmp 를 건드리지도 않는다.
					_sherbet_val_profile = tmp;
					val_changed = true;
					if (rep.unknown_items > 0 || rep.bad_values > 0)
					{
						val_msg_kind = 3; val_msg_timer = 4.0f;
						val_msg = "\xEC\xBD\x94\xEB\x93\x9C\xEB\xA5\xBC \xEB\xB6\x88\xEB\x9F\xAC\xEC\x99\x94\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEB\x8B\xA4\xEB\xA7\x8C Sherbet \xEC\x9D\xB4 \xEB\xAA\xA8\xEB\xA5\xB4\xEB\x8A\x94 \xED\x95\xAD\xEB\xAA\xA9\xEC\x9D\xB4 \xEC\x9E\x88\xEC\x96\xB4 \xEA\xB7\xB8 \xEB\xB6\x80\xEB\xB6\x84\xEC\x9D\x80 \xEA\xB8\xB0\xEB\xB3\xB8\xEA\xB0\x92\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4" /* 코드를 불러왔어요 — 다만 Sherbet 이 모르는 항목이 있어 그 부분은 기본값입니다 */;
					}
					else
					{
						val_msg_kind = 1; val_msg_timer = 4.0f;
						val_msg = "\xEC\xBD\x94\xEB\x93\x9C\xEB\xA5\xBC \xEB\xB6\x88\xEB\x9F\xAC\xEC\x99\x94\xEC\x96\xB4\xEC\x9A\x94" /* 코드를 불러왔어요 */;
					}
				}
				else
				{
					// ⚠️ 실패해도 지금 조준점은 **한 글자도 안 바뀐다.** 이유를 그대로 보여준다.
					val_msg_kind = 2; val_msg_timer = 4.0f;
					switch (rep.error)
					{
					case xhr::parse_error::ok:
						break;
					case xhr::parse_error::empty:
						val_msg = "\xEC\xBD\x94\xEB\x93\x9C\xEA\xB0\x80 \xEB\xB9\x84\xEC\x96\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94" /* 코드가 비어 있어요 */;
						break;
					case xhr::parse_error::too_long:
						val_msg = "\xEC\xBD\x94\xEB\x93\x9C\xEA\xB0\x80 \xEB\x84\x88\xEB\xAC\xB4 \xEA\xB8\xB8\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEC\xBD\x94\xEB\x93\x9C\xEA\xB0\x80 \xEB\xA7\x9E\xEB\x8A\x94\xEC\xA7\x80 \xED\x99\x95\xEC\x9D\xB8\xED\x95\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94" /* 코드가 너무 길어요 — 조준점 코드가 맞는지 확인해 주세요 */;
						break;
					case xhr::parse_error::illegal_char:
						val_msg = "\xEC\xBD\x94\xEB\x93\x9C\xEC\x97\x90 \xEC\x93\xB8 \xEC\x88\x98 \xEC\x97\x86\xEB\x8A\x94 \xEB\xAC\xB8\xEC\x9E\x90\xEA\xB0\x80 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB3\xB5\xEB\xB0\xB1\xEC\x9D\xB4\xEB\x82\x98 \xED\x8A\xB9\xEC\x88\x98\xEB\xAC\xB8\xEC\x9E\x90\xEA\xB0\x80 \xEC\x84\x9E\xEC\x9D\xB4\xEC\xA7\x80 \xEC\x95\x8A\xEC\x95\x98\xEB\x8A\x94\xEC\xA7\x80 \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94" /* 코드에 쓸 수 없는 문자가 있어요 — 공백이나 특수문자가 섞이지 않았는지 보세요 */;
						break;
					case xhr::parse_error::bad_prefix:
						val_msg = "\xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEC\xBD\x94\xEB\x93\x9C\xEA\xB0\x80 \xEC\x95\x84\xEB\x8B\x88\xEC\x97\x90\xEC\x9A\x94 \xE2\x80\x94 \xEC\xBD\x94\xEB\x93\x9C\xEB\x8A\x94 \xED\x95\xAD\xEC\x83\x81 0 \xEC\x9C\xBC\xEB\xA1\x9C \xEC\x8B\x9C\xEC\x9E\x91\xED\x95\xA9\xEB\x8B\x88\xEB\x8B\xA4" /* 발로란트 조준점 코드가 아니에요 — 코드는 항상 0 으로 시작합니다 */;
						break;
					case xhr::parse_error::empty_token:
						val_msg = "\xEC\xBD\x94\xEB\x93\x9C \xEC\xA4\x91\xEA\xB0\x84\xEC\x9D\xB4 \xEB\xB9\x84\xEC\x96\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\x84\xB8\xEB\xAF\xB8\xEC\xBD\x9C\xEB\xA1\xA0\xEC\x9D\xB4 \xEB\x91\x90 \xEB\xB2\x88 \xEB\xB6\x99\xEC\x97\x88\xEA\xB1\xB0\xEB\x82\x98 \xEB\xA7\xA8 \xEB\x81\x9D\xEC\x97\x90 \xEB\x82\xA8\xEC\x95\x84 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94" /* 코드 중간이 비어 있어요 — 세미콜론이 두 번 붙었거나 맨 끝에 남아 있어요 */;
						break;
					case xhr::parse_error::dangling_key:
						val_msg = "\xEC\xBD\x94\xEB\x93\x9C\xEA\xB0\x80 \xEC\x9E\x98\xEB\xA0\xB8\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEB\x81\x9D\xEC\x9D\xB4 \xEC\x88\xAB\xEC\x9E\x90\xEB\xA1\x9C \xEB\x81\x9D\xEB\x82\xA0 \xEB\x95\x8C\xEA\xB9\x8C\xEC\xA7\x80 \xEC\xA7\x80\xEC\x9A\xB0\xEA\xB3\xA0 \xEB\x8B\xA4\xEC\x8B\x9C \xEB\xB6\x99\xEC\x97\xAC\xEB\x84\xA3\xEC\x9C\xBC\xEC\x84\xB8\xEC\x9A\x94" /* 코드가 잘렸어요 — 끝이 숫자로 끝날 때까지 지우고 다시 붙여넣으세요 */;
						break;
					}
				}
			}
			ImGui::SameLine();
			if (ImGui::Button(ICON_FK_FLOPPY "  " "\xEC\xBD\x94\xEB\x93\x9C \xEB\xB3\xB5\xEC\x82\xAC" /* 코드 복사 */))
			{
				ImGui::SetClipboardText(_sherbet_val_code.c_str());
				val_msg_kind = 1; val_msg_timer = 4.0f;
				val_msg = "\xEC\xBD\x94\xEB\x93\x9C\xEB\xA5\xBC \xED\x81\xB4\xEB\xA6\xBD\xEB\xB3\xB4\xEB\x93\x9C\xEC\x97\x90 \xEB\xB3\xB5\xEC\x82\xAC\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94" /* 코드를 클립보드에 복사했어요 */;
			}
			ImGui::SameLine();
			if (ImGui::Button(ICON_FK_UNDO "  " "\xEA\xB8\xB0\xEB\xB3\xB8\xEA\xB0\x92" /* 기본값 */))
			{
				_sherbet_val_profile = xhr::profile();
				val_changed = true;
				val_msg_kind = 1; val_msg_timer = 4.0f;
				val_msg = "\xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8 \xEA\xB8\xB0\xEB\xB3\xB8 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x90\x98\xEB\x8F\x8C\xEB\xA0\xB8\xEC\x96\xB4\xEC\x9A\x94" /* 발로란트 기본 조준점으로 되돌렸어요 */;
			}
			// 코드를 직접 구할 필요 없이 진열대에서 고르는 길. 여기서 안내하지 않으면
			// 마켓 안에 조준점이 있다는 것을 아무도 모른다(마켓 = 테마라는 인식이 이미 있다).
			ImGui::SameLine();
			if (ImGui::Button(ICON_FK_SHOPPING_CART "  " "\xEB\xA7\x88\xEC\xBC\x93\xEC\x97\x90\xEC\x84\x9C \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEA\xB3\xA0\xEB\xA5\xB4\xEA\xB8\xB0" /* 마켓에서 조준점 고르기 */))
			{
				_sherbet_tab = 1;          // 「마켓」 탭
				_sherbet_market_seg = 2;   // 조준점 세그먼트
			}
			ImGui::TextDisabled("%s", "'\xEB\xA7\x88\xEC\xBC\x93' \xED\x83\xAD > \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEC\x97\x90\xEC\x84\x9C \xEA\xB3\xA8\xEB\x9D\xBC \xEC\x93\xB0\xEA\xB1\xB0\xEB\x82\x98, \xEC\xA7\x80\xEA\xB8\x88 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\x84 \xEC\xA0\x80\xEC\x9E\xA5\xED\x95\xB4 \xEB\x91\x98 \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94" /* 「마켓」 탭 > 조준점 에서 골라 쓰거나, 지금 조준점을 저장해 둘 수 있어요 */);

			val_msg_timer -= _imgui_context->IO.DeltaTime;
			if (val_msg_timer <= 0.0f)
				{ val_msg_kind = 0; val_msg.clear(); }
			if (val_msg_kind != 0 && !val_msg.empty())
			{
				ImVec4 c = (val_msg_kind == 2) ? sherbet::status_color(sherbet::status::bad)
				         : (val_msg_kind == 3) ? sherbet::status_color(sherbet::status::warn)
				                               : sherbet::status_color(sherbet::status::good);
				c.w = ImMin(1.0f, val_msg_timer); // 마지막 1초 페이드
				const char *const icon = (val_msg_kind == 2) ? ICON_FK_CANCEL : (val_msg_kind == 3) ? ICON_FK_WARNING : ICON_FK_OK;
				ImGui::PushStyleColor(ImGuiCol_Text, c);
				ImGui::TextWrapped("%s  %s", icon, val_msg.c_str());
				ImGui::PopStyleColor();
			}
		}
		sherbet::end_card();
		ImGui::Spacing();

		// ── 미리보기 ─────────────────────────────────────────────────────
		// 오버레이가 열려 있는 동안은 진짜 조준점이 이 창 뒤에 가려진다. 조준점은
		// 눈으로 보면서 맞추는 물건이므로 같은 build_crosshair() 로 여기에도 그린다.
		// 배경을 반은 밝게 반은 어둡게 둔다 — 검은 윤곽선이 실제로 어떻게 보이는지는
		// 두 배경에서 완전히 다르고, 그게 윤곽선을 켜는 이유 그 자체다.
		{
			const float pv_w = ImGui::GetContentRegionAvail().x;
			const float pv_h = 150.0f;
			const ImVec2 pv0 = ImGui::GetCursorScreenPos();
			const ImVec2 pv1(pv0.x + pv_w, pv0.y + pv_h);
			ImGui::InvisibleButton("##val_preview", ImVec2(pv_w, pv_h));

			ImDrawList *const pdl = ImGui::GetWindowDrawList();
			const float pv_mid = pv0.x + pv_w * 0.5f;
			pdl->AddRectFilled(pv0, ImVec2(pv_mid, pv1.y), IM_COL32(206, 209, 214, 255));
			pdl->AddRectFilled(ImVec2(pv_mid, pv0.y), pv1, IM_COL32(24, 25, 30, 255));
			pdl->PushClipRect(pv0, pv1, true);

			static std::vector<sherbet::crosshair::quad> pv_quads;
			xhr::build_crosshair(VL,
				static_cast<int>(std::floor(pv0.x + pv_w * 0.5f)),
				static_cast<int>(std::floor(pv0.y + pv_h * 0.5f)), 0.0f, 0.0f, pv_quads);
			for (const xhr::quad &q : pv_quads)
				pdl->AddRectFilled(
					ImVec2(static_cast<float>(q.r.x), static_cast<float>(q.r.y)),
					ImVec2(static_cast<float>(q.r.x + q.r.w), static_cast<float>(q.r.y + q.r.h)),
					IM_COL32(q.color.r, q.color.g, q.color.b, q.alpha), 0.0f);

			pdl->PopClipRect();
			ImGui::TextDisabled("%s", "\xEB\xAF\xB8\xEB\xA6\xAC\xEB\xB3\xB4\xEA\xB8\xB0 (\xEC\x8B\xA4\xEC\xA0\x9C \xED\x81\xAC\xEA\xB8\xB0) \xE2\x80\x94 \xEC\x99\xBC\xEC\xAA\xBD\xEC\x9D\x80 \xEB\xB0\x9D\xEC\x9D\x80 \xEB\xB0\xB0\xEA\xB2\xBD, \xEC\x98\xA4\xEB\xA5\xB8\xEC\xAA\xBD\xEC\x9D\x80 \xEC\x96\xB4\xEB\x91\x90\xEC\x9A\xB4 \xEB\xB0\xB0\xEA\xB2\xBD" /* 미리보기 (실제 크기) — 왼쪽은 밝은 배경, 오른쪽은 어두운 배경 */);
		}
		ImGui::Spacing();

		if (xhr::exceeds_ui_range(VL))
			ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s", ICON_FK_WARNING "  " "\xEC\x9D\xB4 \xEC\xBD\x94\xEB\x93\x9C\xEC\x97\x90\xEB\x8A\x94 \xEC\x8A\xAC\xEB\x9D\xBC\xEC\x9D\xB4\xEB\x8D\x94 \xEB\xB2\x94\xEC\x9C\x84\xEB\xA5\xBC \xEB\x84\x98\xEB\x8A\x94 \xEA\xB0\x92\xEC\x9D\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C \xEA\xB7\xB8\xEB\xA0\xA4\xEC\xA7\x80\xEC\xA7\x80\xEB\xA7\x8C, \xED\x95\xB4\xEB\x8B\xB9 \xEC\x8A\xAC\xEB\x9D\xBC\xEC\x9D\xB4\xEB\x8D\x94\xEB\xA5\xBC \xEA\xB1\xB4\xEB\x93\x9C\xEB\xA6\xAC\xEB\xA9\xB4 \xEB\xB2\x94\xEC\x9C\x84 \xEC\x95\x88\xEC\x9C\xBC\xEB\xA1\x9C \xEC\x9E\x98\xEB\xA6\xBD\xEB\x8B\x88\xEB\x8B\xA4" /* 이 코드에는 슬라이더 범위를 넘는 값이 있어요 — 그대로 그려지지만, 해당 슬라이더를 건드리면 범위 안으로 잘립니다 */);

		// ── 조준점 (색 · 윤곽선 · 중앙 점 · 오차 토글) ────────────────────
		if (s_sherbet_xh_jump_color)
			ImGui::SetNextItemOpen(true);
		if (ImGui::TreeNodeEx("##val_general", ImGuiTreeNodeFlags_DefaultOpen, "%s", "\xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90" /* 조준점 */))
		{
			if (s_sherbet_xh_jump_color)
			{
				ImGui::SetScrollHereY(0.15f); // 바로 아래 색 칸이 화면 위쪽에 오게
				s_sherbet_xh_jump_color = false;
			}
			static const char *const kColorNames[9] = {
				"\xED\x9D\xB0\xEC\x83\x89" /* 흰색 */, "\xEC\xB4\x88\xEB\xA1\x9D" /* 초록 */, "\xEC\x97\xB0\xEB\x91\x90" /* 연두 */, "\xEB\x85\xB8\xEB\x9E\x91\xEC\x97\xB0\xEB\x91\x90" /* 노랑연두 */, "\xEB\x85\xB8\xEB\x9E\x91" /* 노랑 */,
				"\xEC\x8B\x9C\xEC\x95\x88" /* 시안 */, "\xEB\xB6\x84\xED\x99\x8D" /* 분홍 */, "\xEB\xB9\xA8\xEA\xB0\x95" /* 빨강 */, "\xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80" /* 커스텀 */ };

			const int ci_show = (VL.color_index >= 0 && VL.color_index <= 8) ? VL.color_index : 8;
			if (ImGui::BeginCombo("\xEC\x83\x89" /* 색 */, kColorNames[ci_show]))
			{
				for (int i = 0; i < 9; ++i)
				{
					ImGui::PushID(i);
					const xhr::rgb sw = (i == 8)
						? xhr::rgb { VL.custom_color.r, VL.custom_color.g, VL.custom_color.b }
						: xhr::preset_color(i);
					ImGui::ColorButton("##sw",
						ImVec4(sw.r / 255.0f, sw.g / 255.0f, sw.b / 255.0f, 1.0f),
						ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, ImVec2(16, 16));
					ImGui::SameLine();
					if (ImGui::Selectable(kColorNames[i], VL.color_index == i))
					{
						// §2.8 커스텀은 c;8 + b;1 이 한 세트다. 프리셋을 고르면 둘 다 되돌린다.
						VL.color_index = i;
						VL.use_custom_color = (i == 8);
						val_changed = true;
					}
					ImGui::PopID();
				}
				ImGui::EndCombo();
			}
			if (xhr::uses_custom_color(VL))
			{
				float cc[3] = { VL.custom_color.r / 255.0f, VL.custom_color.g / 255.0f, VL.custom_color.b / 255.0f };
				if (ImGui::ColorEdit3("\xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80 \xEC\x83\x89" /* 커스텀 색 */, cc))
				{
					VL.custom_color.r = xhr::byte_from_unit(cc[0]);
					VL.custom_color.g = xhr::byte_from_unit(cc[1]);
					VL.custom_color.b = xhr::byte_from_unit(cc[2]);
					val_changed = true;
				}
			}

			val_changed |= ImGui::Checkbox("\xEC\x9C\xA4\xEA\xB3\xBD\xEC\x84\xA0" /* 윤곽선 */, &VL.has_outline);
			if (VL.has_outline)
			{
				val_changed |= ImGui::SliderInt("\xEC\x9C\xA4\xEA\xB3\xBD\xEC\x84\xA0 \xEB\x91\x90\xEA\xBB\x98" /* 윤곽선 두께 */, &VL.outline_thickness, xhr::kUiOutlineThickness.lo, xhr::kUiOutlineThickness.hi);
				val_changed |= ImGui::SliderFloat("\xEC\x9C\xA4\xEA\xB3\xBD\xEC\x84\xA0 \xED\x88\xAC\xEB\xAA\x85\xEB\x8F\x84" /* 윤곽선 투명도 */, &VL.outline_opacity, 0.0f, 1.0f, "%.2f");
				ImGui::TextDisabled("%s", "\xEC\x9C\xA4\xEA\xB3\xBD\xEC\x84\xA0 \xEC\x83\x89\xEC\x9D\x80 \xED\x95\xAD\xEC\x83\x81 \xEA\xB2\x80\xEC\xA0\x95\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4 \xE2\x80\x94 \xEA\xB3\xB5\xEC\x9C\xA0 \xEC\xBD\x94\xEB\x93\x9C\xEC\x97\x90 \xEC\x83\x89 \xED\x95\xAD\xEB\xAA\xA9\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94" /* 윤곽선 색은 항상 검정입니다 — 공유 코드에 색 항목이 없어요 */);
			}

			val_changed |= ImGui::Checkbox("\xEC\xA4\x91\xEC\x95\x99 \xEC\xA0\x90" /* 중앙 점 */, &VL.show_center_dot);
			if (VL.show_center_dot)
			{
				val_changed |= ImGui::SliderInt("\xEC\xA4\x91\xEC\x95\x99 \xEC\xA0\x90 \xED\x81\xAC\xEA\xB8\xB0" /* 중앙 점 크기 */, &VL.center_dot_size, xhr::kUiCenterDotSize.lo, xhr::kUiCenterDotSize.hi);
				val_changed |= ImGui::SliderFloat("\xEC\xA4\x91\xEC\x95\x99 \xEC\xA0\x90 \xED\x88\xAC\xEB\xAA\x85\xEB\x8F\x84" /* 중앙 점 투명도 */, &VL.center_dot_opacity, 0.0f, 1.0f, "%.2f");
				ImGui::TextDisabled("%s", "\xEC\x9B\x90\xEC\x9D\xB4 \xEC\x95\x84\xEB\x8B\x88\xEB\x9D\xBC \xEC\xA0\x95\xEC\x82\xAC\xEA\xB0\x81\xED\x98\x95\xEC\x9D\xB4\xEA\xB3\xA0, \xEA\xB0\x92\xEC\x9D\x80 \xED\x95\x9C \xEB\xB3\x80\xEC\x9D\x98 \xEA\xB8\xB8\xEC\x9D\xB4\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4" /* 원이 아니라 정사각형이고, 값은 한 변의 길이입니다 */);
			}

			val_changed |= ImGui::Checkbox("\xEC\x82\xAC\xEA\xB2\xA9 \xEC\xA4\x91 \xEC\x9C\x84\xEC\xAA\xBD \xED\x8C\x94 \xED\x9D\x90\xEB\xA6\xAC\xEA\xB2\x8C" /* 사격 중 위쪽 팔 흐리게 */, &VL.fade_with_firing_error);
			val_changed |= ImGui::Checkbox("\xED\x9C\xB4\xEC\xA7\x80 \xEC\x83\x81\xED\x83\x9C \xEA\xB0\x84\xEA\xB2\xA9 \xEB\xB3\xB4\xEC\xA0\x95 \xEB\x81\x84\xEA\xB8\xB0" /* 휴지 상태 간격 보정 끄기 */, &VL.fix_min_error);
			ImGui::TextDisabled("%s", "\xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8\xEB\x8A\x94 \xEA\xB0\x80\xEB\xA7\x8C\xED\x9E\x88 \xEC\x84\x9C \xEC\x9E\x88\xEC\x96\xB4\xEB\x8F\x84 \xEC\x84\xA4\xEC\xA0\x95\xEA\xB0\x92\xEB\xB3\xB4\xEB\x8B\xA4 4px \xEB\x8D\x94 \xEB\xB2\x8C\xEC\x96\xB4\xEC\xA0\xB8 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94. \xEC\x9D\xB4\xEA\xB1\xB8 \xEC\xBC\x9C\xEB\xA9\xB4 \xEC\x84\xA4\xEC\xA0\x95\xEA\xB0\x92 \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C \xEB\xB6\x99\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4" /* 발로란트는 가만히 서 있어도 설정값보다 4px 더 벌어져 있어요. 이걸 켜면 설정값 그대로 붙습니다 */);
			ImGui::TreePop();
		}

		// ── 안쪽선 / 바깥선 ───────────────────────────────────────────────
		// inner 와 outer 는 **범위가 다르다**(설계 §1.3). 같게 두면 발로란트 유저가 바로 알아챈다.
		const auto val_line_ui = [&](const char *id, xhr::line &Ln, const xhr::int_range &len_r, const xhr::int_range &off_r)
		{
			ImGui::PushID(id);
			val_changed |= ImGui::Checkbox("\xEC\x84\xA0 \xED\x91\x9C\xEC\x8B\x9C" /* 선 표시 */, &Ln.show_lines);
			if (Ln.show_lines)
			{
				val_changed |= ImGui::SliderInt("\xEB\x91\x90\xEA\xBB\x98" /* 두께 */, &Ln.thickness, xhr::kUiLineThickness.lo, xhr::kUiLineThickness.hi);
				val_changed |= ImGui::SliderInt("\xEA\xB8\xB8\xEC\x9D\xB4" /* 길이 */, &Ln.length, len_r.lo, len_r.hi);
				val_changed |= ImGui::Checkbox("\xEC\x84\xB8\xEB\xA1\x9C \xEA\xB8\xB8\xEC\x9D\xB4 \xEB\x94\xB0\xEB\xA1\x9C \xEC\xA7\x80\xEC\xA0\x95" /* 세로 길이 따로 지정 */, &Ln.allow_vert_scaling);
				if (Ln.allow_vert_scaling)
					val_changed |= ImGui::SliderInt("\xEC\x84\xB8\xEB\xA1\x9C \xEA\xB8\xB8\xEC\x9D\xB4" /* 세로 길이 */, &Ln.length_vertical, xhr::kUiLineLengthVertical.lo, xhr::kUiLineLengthVertical.hi);
				val_changed |= ImGui::SliderInt("\xEC\xA4\x91\xEC\x95\x99 \xEA\xB0\x84\xEA\xB2\xA9" /* 중앙 간격 */, &Ln.offset, off_r.lo, off_r.hi);
				val_changed |= ImGui::SliderFloat("\xED\x88\xAC\xEB\xAA\x85\xEB\x8F\x84" /* 투명도 */, &Ln.opacity, 0.0f, 1.0f, "%.2f");
				val_changed |= ImGui::Checkbox("\xEC\x9D\xB4\xEB\x8F\x99 \xEC\x98\xA4\xEC\xB0\xA8" /* 이동 오차 */, &Ln.show_movement_error);
				if (Ln.show_movement_error)
					val_changed |= ImGui::SliderFloat("\xEC\x9D\xB4\xEB\x8F\x99 \xEC\x98\xA4\xEC\xB0\xA8 \xEB\xB0\xB0\xEC\x9C\xA8" /* 이동 오차 배율 */, &Ln.movement_error_scale, xhr::kUiErrorScale.lo, xhr::kUiErrorScale.hi, "%.2f");
				val_changed |= ImGui::Checkbox("\xEB\xB0\x9C\xEC\x82\xAC \xEC\x98\xA4\xEC\xB0\xA8" /* 발사 오차 */, &Ln.show_shooting_error);
				if (Ln.show_shooting_error)
					val_changed |= ImGui::SliderFloat("\xEB\xB0\x9C\xEC\x82\xAC \xEC\x98\xA4\xEC\xB0\xA8 \xEB\xB0\xB0\xEC\x9C\xA8" /* 발사 오차 배율 */, &Ln.firing_error_scale, xhr::kUiErrorScale.lo, xhr::kUiErrorScale.hi, "%.2f");
			}
			ImGui::PopID();
		};

		if (ImGui::TreeNodeEx("##val_inner", ImGuiTreeNodeFlags_DefaultOpen, "%s", "\xEC\x95\x88\xEC\xAA\xBD\xEC\x84\xA0" /* 안쪽선 */))
		{
			val_line_ui("inner", VL.inner, xhr::kUiInnerLineLength, xhr::kUiInnerLineOffset);
			ImGui::TreePop();
		}
		if (ImGui::TreeNodeEx("##val_outer", ImGuiTreeNodeFlags_DefaultOpen, "%s", "\xEB\xB0\x94\xEA\xB9\xA5\xEC\x84\xA0" /* 바깥선 */))
		{
			val_line_ui("outer", VL.outer, xhr::kUiOuterLineLength, xhr::kUiOuterLineOffset);
			ImGui::TreePop();
		}

		// ── 오차 애니메이션 (§4) ───────────────────────────────────────────
		if (ImGui::TreeNodeEx("##val_error", ImGuiTreeNodeFlags_DefaultOpen, "%s", "\xEC\x98\xA4\xEC\xB0\xA8 \xEC\x95\xA0\xEB\x8B\x88\xEB\xA9\x94\xEC\x9D\xB4\xEC\x85\x98 (\xEC\x9B\x80\xEC\xA7\x81\xEC\x9E\x84/\xEC\x82\xAC\xEA\xB2\xA9)" /* 오차 애니메이션 (움직임/사격) */))
		{
			if (ImGui::Checkbox("\xEC\x98\xA4\xEC\xB0\xA8 \xEC\x95\xA0\xEB\x8B\x88\xEB\xA9\x94\xEC\x9D\xB4\xEC\x85\x98 \xEC\xBC\x9C\xEA\xB8\xB0" /* 오차 애니메이션 켜기 */, &_sherbet_val_err_on))
			{
				_sherbet_val_err = xhr::error_state(); // 껐다 켜면 옛 오차가 남지 않게
				modified = true;
			}
			ImGui::TextDisabled("%s", "\xEC\x96\xB4\xEB\x8A\x90 \xEC\x84\xA0\xEC\x97\x90 \xEC\xA0\x81\xEC\x9A\xA9\xED\x95\xA0\xEC\xA7\x80\xEB\x8A\x94 \xEC\x9C\x84\xEC\x9D\x98 \xEC\x95\x88\xEC\xAA\xBD\xEC\x84\xA0/\xEB\xB0\x94\xEA\xB9\xA5\xEC\x84\xA0 \xED\x95\xAD\xEB\xAA\xA9\xEC\x97\x90\xEC\x84\x9C \xEB\x94\xB0\xEB\xA1\x9C \xEC\xBC\xAD\xEB\x8B\x88\xEB\x8B\xA4" /* 어느 선에 적용할지는 위의 안쪽선/바깥선 항목에서 따로 켭니다 */);

			if (_sherbet_val_err_on)
			{
				// ⚠️ 감추지 않는다(설계 §5). 이동 오차는 *캐릭터 속도*의 함수인데 우리가 가진 건
				//    *키 입력*이라 물리량 자체가 다르다. 이걸 숨기면 "왜 안 벌어지죠?" 문의가 온다.
				ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s", ICON_FK_WARNING "  " "\xEC\x9D\xB4\xEB\x8F\x99 \xEC\x98\xA4\xEC\xB0\xA8\xEB\x8A\x94 \xED\x82\xA4 \xEC\x9E\x85\xEB\xA0\xA5\xEC\x9C\xBC\xEB\xA1\x9C \xED\x9D\x89\xEB\x82\xB4 \xEB\x82\xB8 \xEA\xB0\x92\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94" /* 이동 오차는 키 입력으로 흉내 낸 값이에요 */);
				ImGui::TextWrapped("%s", "\xEA\xB2\x8C\xEC\x9E\x84 \xEB\xA9\x94\xEB\xAA\xA8\xEB\xA6\xAC\xEB\xA5\xBC \xEC\x9D\xBD\xEC\xA7\x80 \xEC\x95\x8A\xEA\xB8\xB0 \xEB\x95\x8C\xEB\xAC\xB8\xEC\x97\x90 \xEC\x8B\xA4\xEC\xA0\x9C \xEC\xBA\x90\xEB\xA6\xAD\xED\x84\xB0 \xEC\x86\x8D\xEB\x8F\x84\xEB\xA5\xBC \xEC\x95\x8C \xEC\x88\x98 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94. \xEB\x84\x89\xEB\xB0\xB1\xC2\xB7\xEC\x8A\xAC\xEB\xA1\x9C\xEC\x9A\xB0\xC2\xB7\xEA\xB2\xBD\xEC\x82\xAC\xC2\xB7\xEC\xB0\xA8\xEB\x9F\x89\xC2\xB7\xEB\xAC\xBC\xEC\x86\x8D\xC2\xB7\xEC\x95\x89\xEA\xB8\xB0\xEB\x8A\x94 \xEB\xB0\x98\xEC\x98\x81\xEB\x90\x98\xEC\xA7\x80 \xEC\x95\x8A\xEA\xB3\xA0, \xED\x82\xA4\xEB\xA5\xBC \xEC\x95\x88 \xEB\x88\x8C\xEB\x9F\xAC\xEB\x8F\x84 \xEB\xB0\x80\xEB\xA0\xA4\xEB\x82\x98\xEB\x8A\x94 \xEC\x83\x81\xED\x99\xA9\xEC\x97\x90\xEC\x84\x9C\xEB\x8A\x94 \xEC\x98\xA4\xEC\xB0\xA8\xEA\xB0\x80 0 \xEC\x9C\xBC\xEB\xA1\x9C \xEB\xB3\xB4\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4. \xEC\x82\xAC\xEA\xB2\xA9 \xEC\x98\xA4\xEC\xB0\xA8\xEB\x8A\x94 \xED\x81\xB4\xEB\xA6\xAD\xEC\x9D\x84 \xEC\xA0\x95\xED\x99\x95\xED\x9E\x88 \xEA\xB0\x90\xEC\xA7\x80\xED\x95\x98\xEB\xAF\x80\xEB\xA1\x9C \xED\x9B\xA8\xEC\x94\xAC \xEC\x9E\x98 \xEB\xA7\x9E\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4." /* 게임 메모리를 읽지 않기 때문에 실제 캐릭터 속도를 알 수 없어요. 넉백·슬로우·경사·차량·물속·앉기는 반영되지 않고, 키를 안 눌러도 밀려나는 상황에서는 오차가 0 으로 보입니다. 사격 오차는 클릭을 정확히 감지하므로 훨씬 잘 맞습니다. */);
				ImGui::Spacing();

				ImGui::SeparatorText("\xEC\x82\xAC\xEA\xB2\xA9" /* 사격 */);
				modified |= ImGui::SliderFloat("1\xEB\xB0\x9C\xEB\x8B\xB9 \xED\x99\x95\xEC\x9E\xA5(px)" /* 1발당 확장(px) */, &_sherbet_val_tune.fire_per_shot_px, 0.0f, 10.0f, "%.2f");
				modified |= ImGui::SliderFloat("\xEC\xB5\x9C\xEB\x8C\x80 \xED\x99\x95\xEC\x9E\xA5(px)" /* 최대 확장(px) */, &_sherbet_val_tune.fire_max_px, 0.0f, 60.0f, "%.1f");
				modified |= ImGui::SliderFloat("\xEA\xB0\x80\xEC\xA0\x95 \xEC\x97\xB0\xEC\x82\xAC \xEC\x86\x8D\xEB\x8F\x84(rpm)" /* 가정 연사 속도(rpm) */, &_sherbet_val_tune.fire_rate_rpm, 60.0f, 1200.0f, "%.0f");
				ImGui::TextDisabled("%s", "\xEB\x88\x84\xEB\xA5\xB4\xEA\xB3\xA0 \xEC\x9E\x88\xEC\x9D\x84 \xEB\x95\x8C \xEC\x9D\xB4 \xEC\x86\x8D\xEB\x8F\x84\xEB\xA1\x9C \xEC\x8F\x9C\xEB\x8B\xA4\xEA\xB3\xA0 \xEA\xB0\x80\xEC\xA0\x95\xED\x95\xA9\xEB\x8B\x88\xEB\x8B\xA4 \xE2\x80\x94 3\xEC\xA0\x90\xEC\x82\xAC\xEB\x82\x98 \xEB\xB0\x98\xEC\x9E\x90\xEB\x8F\x99 \xEC\x97\xB0\xED\x83\x80\xEB\x8A\x94 \xEC\x96\xB4\xEA\xB8\x8B\xEB\x82\x98\xEC\x9A\x94" /* 누르고 있을 때 이 속도로 쏜다고 가정합니다 — 3점사나 반자동 연타는 어긋나요 */);
				modified |= ImGui::SliderFloat("\xED\x9A\x8C\xEB\xB3\xB5 \xEC\x8B\x9C\xEA\xB0\x84(\xEC\xB4\x88)" /* 회복 시간(초) */, &_sherbet_val_tune.recovery_time, 0.05f, 2.0f, "%.3f");
				ImGui::TextDisabled("%s", "\xEB\xA7\x88\xEC\xA7\x80\xEB\xA7\x89 \xEB\xB0\x9C \xEC\x9D\xB4\xED\x9B\x84 \xED\x95\x9C \xEB\xB0\x9C \xEA\xB0\x84\xEA\xB2\xA9\xEC\x9D\xB4 \xEC\xA7\x80\xEB\x82\x98\xEB\xA9\xB4 \xEC\x9D\xB4 \xEC\x8B\x9C\xEA\xB0\x84\xEC\x97\x90 \xEA\xB1\xB8\xEC\xB3\x90 \xEC\x9B\x90\xEB\x9E\x98\xEB\x8C\x80\xEB\xA1\x9C \xEB\x8F\x8C\xEC\x95\x84\xEC\x98\xB5\xEB\x8B\x88\xEB\x8B\xA4" /* 마지막 발 이후 한 발 간격이 지나면 이 시간에 걸쳐 원래대로 돌아옵니다 */);
				modified |= ImGui::SliderFloat("\xEC\x9C\x84\xEC\xAA\xBD \xED\x8C\x94 \xED\x9D\x90\xEB\xA0\xA4\xEC\xA7\x80\xEB\x8A\x94 \xEC\xA0\x95\xEB\x8F\x84" /* 위쪽 팔 흐려지는 정도 */, &_sherbet_val_tune.fade_depth, 0.0f, 1.0f, "%.2f");

				ImGui::SeparatorText("\xEC\x9D\xB4\xEB\x8F\x99" /* 이동 */);
				modified |= ImGui::SliderFloat("\xEA\xB1\xB7\xEA\xB8\xB0 \xEC\xB5\x9C\xEB\x8C\x80 \xED\x99\x95\xEC\x9E\xA5(px)" /* 걷기 최대 확장(px) */, &_sherbet_val_tune.walk_err_px, 0.0f, 40.0f, "%.1f");
				modified |= ImGui::SliderFloat("\xEB\x8B\xAC\xEB\xA6\xAC\xEA\xB8\xB0 \xEC\xB5\x9C\xEB\x8C\x80 \xED\x99\x95\xEC\x9E\xA5(px)" /* 달리기 최대 확장(px) */, &_sherbet_val_tune.run_err_px, 0.0f, 60.0f, "%.1f");
				modified |= ImGui::SliderFloat("\xEB\xAC\xB4\xEC\x8B\x9C \xEA\xB5\xAC\xEA\xB0\x84(deadzone)" /* 무시 구간(deadzone) */, &_sherbet_val_tune.deadzone, 0.0f, 0.9f, "%.3f");
				ImGui::TextDisabled("%s", "\xEB\x8B\xAC\xEB\xA6\xAC\xEA\xB8\xB0 \xEC\x86\x8D\xEB\x8F\x84\xEC\x9D\x98 27.5% \xEB\xAF\xB8\xEB\xA7\x8C\xEC\x9D\xB4\xEB\xA9\xB4 \xEC\x98\xA4\xEC\xB0\xA8 0 \xE2\x80\x94 \xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8 \xEA\xB3\xB5\xEC\x8B\x9D \xED\x8C\xA8\xEC\xB9\x98\xEB\x85\xB8\xED\x8A\xB8 \xEA\xB0\x92\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4" /* 달리기 속도의 27.5% 미만이면 오차 0 — 발로란트 공식 패치노트 값입니다 */);
				modified |= ImGui::SliderFloat("\xEA\xB0\x80\xEC\x86\x8D(1/\xEC\xB4\x88)" /* 가속(1/초) */, &_sherbet_val_tune.move_accel, 1.0f, 60.0f, "%.1f");
				modified |= ImGui::SliderFloat("\xEA\xB0\x90\xEC\x86\x8D(1/\xEC\xB4\x88)" /* 감속(1/초) */, &_sherbet_val_tune.move_decel, 1.0f, 60.0f, "%.1f");
				modified |= ImGui::SliderFloat("\xEA\xB1\xB7\xEA\xB8\xB0 \xEC\x86\x8D\xEB\x8F\x84 \xEB\xB9\x84\xEC\x9C\xA8" /* 걷기 속도 비율 */, &_sherbet_val_tune.walk_speed, 0.0f, 1.0f, "%.2f");

				ImGui::SeparatorText("\xED\x82\xA4 \xEC\x84\xA4\xEC\xA0\x95" /* 키 설정 */);
				modified |= imgui::key_input_box("\xEC\x95\x9E\xEC\x9C\xBC\xEB\xA1\x9C" /* 앞으로 */, _sherbet_val_key_fwd, *_input);
				modified |= imgui::key_input_box("\xEB\x92\xA4\xEB\xA1\x9C" /* 뒤로 */, _sherbet_val_key_back, *_input);
				modified |= imgui::key_input_box("\xEC\x99\xBC\xEC\xAA\xBD" /* 왼쪽 */, _sherbet_val_key_left, *_input);
				modified |= imgui::key_input_box("\xEC\x98\xA4\xEB\xA5\xB8\xEC\xAA\xBD" /* 오른쪽 */, _sherbet_val_key_right, *_input);
				modified |= imgui::key_input_box("\xEA\xB1\xB7\xEA\xB8\xB0/\xEB\x8B\xAC\xEB\xA6\xAC\xEA\xB8\xB0 \xEC\x88\x98\xEC\xA0\x95\xED\x82\xA4" /* 걷기/달리기 수정키 */, _sherbet_val_key_walk, *_input);
				modified |= ImGui::Checkbox("\xEC\x88\x98\xEC\xA0\x95\xED\x82\xA4\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEB\x8B\xAC\xEB\xA6\xAC\xEA\xB8\xB0 (GTA/FiveM \xEB\xB0\xA9\xEC\x8B\x9D)" /* 수정키를 누르면 달리기 (GTA/FiveM 방식) */, &_sherbet_val_tune.walk_key_means_run);
				ImGui::TextDisabled("%s", "\xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8\xEB\x8A\x94 Shift \xEA\xB0\x80 \xEA\xB1\xB7\xEA\xB8\xB0, GTA \xEA\xB3\x84\xEC\x97\xB4\xEC\x9D\x80 Shift \xEA\xB0\x80 \xEB\x8B\xAC\xEB\xA6\xAC\xEA\xB8\xB0\xEB\x9D\xBC \xEC\x9D\x98\xEB\xAF\xB8\xEA\xB0\x80 \xEB\xB0\x98\xEB\x8C\x80\xEC\x98\x88\xEC\x9A\x94" /* 발로란트는 Shift 가 걷기, GTA 계열은 Shift 가 달리기라 의미가 반대예요 */);

				modified |= imgui::key_input_box("\xEC\x9D\xBC\xEC\x8B\x9C\xEC\xA0\x95\xEC\xA7\x80 \xED\x95\xAB\xED\x82\xA4" /* 일시정지 핫키 */, _sherbet_val_key_pause, *_input);
				ImGui::TextDisabled("%s", "\xEA\xB2\x8C\xEC\x9E\x84 \xEB\x82\xB4 \xEC\xB1\x84\xED\x8C\x85 \xEC\xA4\x91\xEC\x97\x90\xEB\x8A\x94 WASD \xEA\xB0\x80 \xEC\x9D\xB4\xEB\x8F\x99\xEC\x9C\xBC\xEB\xA1\x9C \xEC\x9E\xA1\xED\x98\x80\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB7\xB8\xEB\x95\x8C \xEC\x9D\xB4 \xED\x82\xA4\xEB\xA1\x9C \xEC\x9E\xA0\xEC\x8B\x9C \xEB\xA9\x88\xEC\xB6\x94\xEC\x84\xB8\xEC\x9A\x94" /* 게임 내 채팅 중에는 WASD 가 이동으로 잡혀요 — 그때 이 키로 잠시 멈추세요 */);
				if (_sherbet_val_err_paused)
					ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s", ICON_FK_WARNING "  " "\xEC\xA7\x80\xEA\xB8\x88 \xEC\x9D\xBC\xEC\x8B\x9C\xEC\xA0\x95\xEC\xA7\x80 \xEC\x83\x81\xED\x83\x9C\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4" /* 지금 일시정지 상태입니다 */);

				ImGui::Spacing();
				ImGui::TextDisabled("\xED\x98\x84\xEC\x9E\xAC \xED\x99\x95\xEC\x9E\xA5: \xEC\x82\xAC\xEA\xB2\xA9 %.1fpx \xC2\xB7 \xEC\x9D\xB4\xEB\x8F\x99 %.1fpx" /* 현재 확장: 사격 %.1fpx · 이동 %.1fpx */,
					static_cast<double>(_sherbet_val_err.fire_px),
					static_cast<double>(xhr::movement_error_px(_sherbet_val_err, _sherbet_val_tune)));
			}
			ImGui::TreePop();
		}

		// ── 고급 · 내보내기 전용 ──────────────────────────────────────────
		if (ImGui::TreeNode("##val_adv", "%s", "\xEA\xB3\xA0\xEA\xB8\x89 (\xEB\x82\xB4\xEB\xB3\xB4\xEB\x82\xB4\xEA\xB8\xB0 \xEC\xA0\x84\xEC\x9A\xA9)" /* 고급 (내보내기 전용) */))
		{
			val_changed |= ImGui::Checkbox("\xEC\xA0\x95\xEC\xA1\xB0\xEC\xA4\x80\xEC\x9D\xB4 \xEC\xA3\xBC \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\x84 \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C \xEC\x82\xAC\xEC\x9A\xA9" /* 정조준이 주 조준점을 그대로 사용 */, &_sherbet_val_profile.ads_copies_primary);
			val_changed |= ImGui::Checkbox("\xEB\xAA\xA8\xEB\x93\xA0 \xEC\xA3\xBC\xEB\xAC\xB4\xEA\xB8\xB0 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xED\x86\xB5\xEC\x9D\xBC" /* 모든 주무기 조준점 통일 */, &_sherbet_val_profile.override_all_primary);
			val_changed |= ImGui::Checkbox("\xEA\xB3\xA0\xEA\xB8\x89 \xEC\x98\xB5\xEC\x85\x98 \xEC\x82\xAC\xEC\x9A\xA9" /* 고급 옵션 사용 */, &_sherbet_val_profile.advanced_options);
			ImGui::TextDisabled("%s", "\xEC\x9D\xB4 \xEC\x84\xB8 \xED\x95\xAD\xEB\xAA\xA9\xEA\xB3\xBC \xEC\xA0\x95\xEC\xA1\xB0\xEC\xA4\x80\xC2\xB7\xEC\xA0\x80\xEA\xB2\xA9 \xEC\xA1\xB0\xEC\xA4\x80\xEA\xB2\xBD \xEC\x84\xA4\xEC\xA0\x95\xEC\x9D\x80 \xED\x99\x94\xEB\xA9\xB4\xEC\x97\x90 \xEA\xB7\xB8\xEB\xA6\xAC\xEC\xA7\x80 \xEC\x95\x8A\xEC\xA7\x80\xEB\xA7\x8C, \xEC\xBD\x94\xEB\x93\x9C\xEB\xA1\x9C \xEB\x82\xB4\xEB\xB3\xB4\xEB\x82\xBC \xEB\x95\x8C \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C \xEC\x9C\xA0\xEC\xA7\x80\xEB\x90\xA9\xEB\x8B\x88\xEB\x8B\xA4" /* 이 세 항목과 정조준·저격 조준경 설정은 화면에 그리지 않지만, 코드로 내보낼 때 그대로 유지됩니다 */);
			ImGui::TreePop();
		}

		// ── 클래식에서 가져오기 ───────────────────────────────────────────
		ImGui::Separator();
		const bool can_migrate = (_sherbet_crosshair_builtin != 0);
		if (!can_migrate)
			ImGui::BeginDisabled();
		if (ImGui::Button(ICON_FK_REFRESH "  " "\xED\x81\xB4\xEB\x9E\x98\xEC\x8B\x9D \xEC\x84\xA4\xEC\xA0\x95\xEC\x97\x90\xEC\x84\x9C \xEA\xB0\x80\xEC\xA0\xB8\xEC\x98\xA4\xEA\xB8\xB0" /* 클래식 설정에서 가져오기 */))
		{
			xhr::classic_crosshair cc;
			cc.shape = _sherbet_crosshair_builtin;
			cc.size = _sherbet_crosshair_size;
			cc.thickness = _sherbet_crosshair_thick;
			cc.gap = _sherbet_crosshair_gap;
			cc.opacity = _sherbet_crosshair_opacity;
			for (int i = 0; i < 4; ++i)
				cc.color[i] = _sherbet_crosshair_col[i];
			VL = xhr::layer_from_classic(cc);
			val_changed = true;
			val_msg_kind = 3; val_msg_timer = 4.0f;
			val_msg = "\xED\x81\xB4\xEB\x9E\x98\xEC\x8B\x9D \xEC\x84\xA4\xEC\xA0\x95\xEC\x9D\x84 \xEA\xB0\x80\xEC\xA0\xB8\xEC\x99\x94\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\x98\xA4\xEC\xB0\xA8 \xEC\x95\xA0\xEB\x8B\x88\xEB\xA9\x94\xEC\x9D\xB4\xEC\x85\x98\xEC\x9D\x80 \xEA\xBA\xBC\xEC\xA7\x84 \xEC\xB1\x84\xEB\xA1\x9C \xEB\x93\xA4\xEC\x96\xB4\xEC\x98\xB5\xEB\x8B\x88\xEB\x8B\xA4(\xEC\x9B\x90\xEB\x9E\x98 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\xB4 \xEC\x9B\x80\xEC\xA7\x81\xEC\x9D\xB4\xEC\xA7\x80 \xEC\x95\x8A\xEC\x95\x98\xEC\x9C\xBC\xEB\xAF\x80\xEB\xA1\x9C). \xED\x95\x84\xEC\x9A\x94\xED\x95\x98\xEB\xA9\xB4 \xEC\x95\x84\xEB\x9E\x98\xEC\x97\x90\xEC\x84\x9C \xEC\xBC\x9C\xEC\x84\xB8\xEC\x9A\x94" /* 클래식 설정을 가져왔어요 — 오차 애니메이션은 꺼진 채로 들어옵니다(원래 조준점이 움직이지 않았으므로). 필요하면 아래에서 켜세요 */;
		}
		if (!can_migrate)
			ImGui::EndDisabled();
		if (!can_migrate)
			ImGui::TextDisabled("%s", "\xEC\x9D\xB4\xEB\xAF\xB8\xEC\xA7\x80 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\x80 \xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8 \xEC\x82\xAC\xEC\x96\x91\xEC\x97\x90 \xEB\x8C\x80\xEC\x9D\x91\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C \xEC\x93\xB0\xEC\x8B\x9C\xEB\xA0\xA4\xEB\xA9\xB4 \xED\x81\xB4\xEB\x9E\x98\xEC\x8B\x9D \xEB\xAA\xA8\xEB\x93\x9C\xEB\xA1\x9C \xEB\x91\x90\xEC\x84\xB8\xEC\x9A\x94" /* 이미지 조준점은 발로란트 사양에 대응이 없어요 — 그대로 쓰시려면 클래식 모드로 두세요 */);
		else
			ImGui::TextDisabled("%s", "\xED\x99\x94\xEB\xA9\xB4 \xEC\x9C\x84\xEC\xB9\x98(X/Y) \xEC\x98\xA4\xED\x94\x84\xEC\x85\x8B\xEC\x9D\x80 \xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8\xEC\x97\x90 \xEB\x8C\x80\xEC\x9D\x91\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4 \xEA\xB0\x80\xEC\xA0\xB8\xEC\x98\xA4\xEC\xA7\x80 \xEC\x95\x8A\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4" /* 화면 위치(X/Y) 오프셋은 발로란트에 대응이 없어 가져오지 않습니다 */);

		// 슬라이더든 가져오기든 프로필이 바뀌면 공유 코드를 다시 만든다.
		// **문자열을 직접 편집하지 않는다** — generate_code() 를 거쳐야 미지 키와
		// 정조준·저격 섹션이 그대로 보존된다(설계 §2.7 규칙 8).
		if (val_changed)
		{
			_sherbet_val_code = xhr::generate_code(_sherbet_val_profile);
			val_code_fresh = false; // 입력 상자를 "Sherbet 이 이해한 코드"로 갱신
			modified = true;
			// 사용자가 직접 만진 코드는 더 이상 마켓 항목이 아니다. 이걸 알려 주지 않으면
			// 다음에 마켓 카드를 눌렀을 때 되돌리기 스냅샷이 갱신되지 않아 **방금 맞춘 값이
			// 사라진다**(설계: sherbet_xhmarket.hpp 의 session).
			sherbet::xhmarket::note_user_edit(_sherbet_xh_session);
		}
		ImGui::Spacing();
	}

	// ── 커스텀 조준점 (설정 탭에서 이동) ─────────────────────────────────────
	if (ImGui::CollapsingHeader("\xED\x81\xB4\xEB\x9E\x98\xEC\x8B\x9D \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 (\xEC\xA0\x90/\xEC\x8B\xAD\xEC\x9E\x90/\xEC\x9B\x90/\xEC\x9D\xB4\xEB\xAF\xB8\xEC\xA7\x80)")) // "클래식 조준점 (점/십자/원/이미지)"
	{
		bool xh_changed = false;
		// 켜고 끄기는 위의 「조준점」 모드 선택이 담당한다 — 여기 체크박스가 또 있으면
		// 둘 중 무엇이 이기는지 알 수 없어진다.
		if (!_sherbet_crosshair_on)
			ImGui::TextDisabled("%s", "\xEC\xA7\x80\xEA\xB8\x88\xEC\x9D\x80 \xEC\x93\xB0\xEC\x9D\xB4\xEC\xA7\x80 \xEC\x95\x8A\xEC\x95\x84\xEC\x9A\x94 \xE2\x80\x94 \xEC\x9C\x84\xEC\x97\x90\xEC\x84\x9C '\xED\x81\xB4\xEB\x9E\x98\xEC\x8B\x9D'\xEC\x9D\x84 \xEA\xB3\xA0\xEB\xA5\xB4\xEB\xA9\xB4 \xEC\xA0\x81\xEC\x9A\xA9\xEB\x90\xA9\xEB\x8B\x88\xEB\x8B\xA4"); // "지금은 쓰이지 않아요 — 위에서 「클래식」을 고르면 적용됩니다"

		const char *const xh_shapes[] = {
			"\xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80 \xEC\x9D\xB4\xEB\xAF\xB8\xEC\xA7\x80", // "커스텀 이미지"
			"\xEC\xA0\x90", "\xEC\x8B\xAD\xEC\x9E\x90", "\xEC\x9B\x90", "\xEC\x8B\xAD\xEC\x9E\x90+\xEC\xA0\x90" }; // 점/십자/원/십자+점
		const int prev_builtin = _sherbet_crosshair_builtin;
		if (ImGui::BeginCombo("\xEB\xAA\xA8\xEC\x96\x91", xh_shapes[ImClamp(_sherbet_crosshair_builtin, 0, 4)])) // "모양"
		{
			for (int i = 0; i < 5; ++i)
				if (ImGui::Selectable(xh_shapes[i], _sherbet_crosshair_builtin == i))
				{ _sherbet_crosshair_builtin = i; xh_changed = true; }
			ImGui::EndCombo();
		}
		if (_sherbet_crosshair_builtin != prev_builtin)
			_sherbet_crosshair_dirty = true;

		if (_sherbet_crosshair_builtin == 0) // 커스텀 이미지 모드
		{
			const std::filesystem::path xh_dir = _config_path.parent_path() / L"Sherbet-Crosshairs";
			static std::vector<std::string> xh_files;
			static bool xh_need_scan = true;
			if (xh_need_scan)
			{
				xh_need_scan = false;
				xh_files.clear();
				std::error_code ec;
				std::filesystem::create_directories(xh_dir, ec); // 없으면 폴더 생성
				for (std::filesystem::directory_iterator it(xh_dir, ec), end; it != end; it.increment(ec))
				{
					if (!it->is_regular_file(ec)) continue;
					std::filesystem::path ext = it->path().extension();
					std::string e = ext.u8string();
					std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					if (e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".bmp" || e == ".tga")
						xh_files.push_back(it->path().filename().u8string());
				}
			}

			if (ImGui::BeginCombo("\xEC\x9D\xB4\xEB\xAF\xB8\xEC\xA7\x80 \xED\x8C\x8C\xEC\x9D\xBC", _sherbet_crosshair_file.empty() ? "-" : _sherbet_crosshair_file.c_str())) // "이미지 파일"
			{
				for (const std::string &f : xh_files)
					if (ImGui::Selectable(f.c_str(), f == _sherbet_crosshair_file))
					{ _sherbet_crosshair_file = f; _sherbet_crosshair_dirty = true; xh_changed = true; }
				ImGui::EndCombo();
			}
			// ⚠️ 세 안내는 **배타적**이다. 로딩 실패가 '폴더에 PNG 없음' 안내와 같이 뜨면
			//    무엇이 문제인지 더 헷갈린다.
			if (_sherbet_crosshair_load == 2)
				ImGui::TextColored(sherbet::status_color(sherbet::status::bad), "%s",
					ICON_FK_CANCEL "  " "\xEC\x9D\xB4 \xEC\x9D\xB4\xEB\xAF\xB8\xEC\xA7\x80\xEB\xA5\xBC \xEC\x9D\xBD\xEC\xA7\x80 \xEB\xAA\xBB\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEB\x8B\xA4\xEB\xA5\xB8 PNG \xEB\xA1\x9C \xEB\x8B\xA4\xEC\x8B\x9C \xEC\xA0\x80\xEC\x9E\xA5\xED\x95\xB4 \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94"); // "이 이미지를 읽지 못했어요 — 다른 PNG 로 다시 저장해 보세요"
			else if (xh_files.empty())
				ImGui::TextDisabled("%s", "\xED\x8F\xB4\xEB\x8D\x94\xEC\x97\x90 PNG \xEC\x97\x86\xEC\x9D\x8C \xE2\x80\x94 '\xED\x8F\xB4\xEB\x8D\x94 \xEC\x97\xB4\xEA\xB8\xB0'\xEB\xA1\x9C \xEC\x9D\xB4\xEB\xAF\xB8\xEC\xA7\x80\xEB\xA5\xBC \xEB\x84\xA3\xEC\x9C\xBC\xEC\x84\xB8\xEC\x9A\x94"); // 없음 안내
			else
				ImGui::TextDisabled("%s", "PNG(\xED\x88\xAC\xEB\xAA\x85 \xEB\xB0\xB0\xEA\xB2\xBD)\xEB\xA5\xBC \xED\x8F\xB4\xEB\x8D\x94\xEC\x97\x90 \xEB\x84\xA3\xEA\xB3\xA0 \xEB\xAA\xA9\xEB\xA1\x9D\xEC\x97\x90\xEC\x84\x9C \xEA\xB3\xA0\xEB\xA5\xB4\xEC\x84\xB8\xEC\x9A\x94"); // 안내

			if (ImGui::Button("\xED\x8F\xB4\xEB\x8D\x94 \xEC\x97\xB4\xEA\xB8\xB0")) // "폴더 열기"
			{
				std::error_code ec;
				std::filesystem::create_directories(xh_dir, ec);
				utils::open_explorer(xh_dir);
				xh_need_scan = true;
			}
			ImGui::SameLine();
			if (ImGui::Button("\xEC\x83\x88\xEB\xA1\x9C\xEA\xB3\xA0\xEC\xB9\xA8")) // "새로고침"
				xh_need_scan = true;
		}

		xh_changed |= ImGui::SliderFloat("\xED\x81\xAC\xEA\xB8\xB0", &_sherbet_crosshair_size, 4.0f, 256.0f, "%.0f"); // "크기"
		if (_sherbet_crosshair_builtin != 0)
		{
			xh_changed |= ImGui::SliderFloat("\xEB\x91\x90\xEA\xBB\x98", &_sherbet_crosshair_thick, 1.0f, 12.0f, "%.1f"); // "두께"
			if (_sherbet_crosshair_builtin == 2 || _sherbet_crosshair_builtin == 4)
				xh_changed |= ImGui::SliderFloat("\xEC\xA4\x91\xEC\x95\x99 \xEA\xB0\x84\xEA\xB2\xA9", &_sherbet_crosshair_gap, 0.0f, 40.0f, "%.0f"); // "중앙 간격"
			xh_changed |= ImGui::ColorEdit4("\xEC\x83\x89\xEC\x83\x81", _sherbet_crosshair_col, ImGuiColorEditFlags_AlphaBar); // "색상"
		}
		xh_changed |= ImGui::SliderFloat("\xED\x88\xAC\xEB\xAA\x85\xEB\x8F\x84", &_sherbet_crosshair_opacity, 0.0f, 1.0f, "%.2f"); // "투명도"
		xh_changed |= ImGui::SliderFloat2("\xEC\x9C\x84\xEC\xB9\x98 X/Y", _sherbet_crosshair_off, -400.0f, 400.0f, "%.0f"); // "위치 X/Y"

		if (xh_changed)
			modified = true;
		ImGui::Spacing();
	}

	if (modified)
		save_config();
}

// SHERBET: 「최적화」 탭의 한 줄 — 왼쪽에 라벨, 정렬된 자리에 값. 값 색으로만 상태를 말한다.
static void sherbet_stat_row(const char *label, float value_x, const ImVec4 &color, const char *value)
{
	ImGui::TextDisabled("%s", label);
	ImGui::SameLine(value_x);
	ImGui::TextColored(color, "%s", value);
}

// SHERBET: 게임 창이 떠 있는 모니터의 주사율(Hz). 0 = 못 읽음(그 줄은 뺀다).
// EnumDisplaySettingsW 는 드라이버까지 내려가는 조회라 공짜가 아니다 — 호출부가 4Hz 로만 부른다.
static int sherbet_monitor_refresh_hz(void *hwnd)
{
	if (hwnd == nullptr)
		return 0;
	const HMONITOR mon = MonitorFromWindow(static_cast<HWND>(hwnd), MONITOR_DEFAULTTONEAREST);
	if (mon == nullptr)
		return 0;
	MONITORINFOEXW mi = {};
	mi.cbSize = sizeof(mi);
	if (!GetMonitorInfoW(mon, &mi))
		return 0;
	DEVMODEW dm = {};
	dm.dmSize = sizeof(dm);
	if (!EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm))
		return 0;
	// 0 과 1 은 "하드웨어 기본값" 이라는 뜻이지 주사율이 아니다.
	return dm.dmDisplayFrequency > 1 ? static_cast<int>(dm.dmDisplayFrequency) : 0;
}

// SHERBET: 「최적화」 탭 잠금 카드 — 탭 하나가 통째로 상품일 때의 진열대.
//
// 여기서도 말 대신 화면을 보여준다: 실제 탭과 **같은 sherbet_stat_row 줄 모양**으로
// 예시 수치를 늘어놓는다. 다만 그 값은 전부 sherbet::paid::demo_optimize_rows() 의
// 고정 문자열이다.
// ⚠️ 잠긴 사람에게 자기 PC 의 진짜 프레임·후처리 비용을 보여주면 그건 미리보기가 아니라
//    기능을 그냥 준 것이다. 이 함수는 런타임 필드를 **한 개도 읽지 않는다** — 그래서
//    실측 코드가 있는 draw_gui_optimize() 본문과 아예 다른 함수로 갈라 두었다.
void reshade::runtime::sherbet_draw_optimize_lock_card(const sherbet::paid::feature &f)
{
	static const char *const kLockExample = "\xEC\x98\x88\xEC\x8B\x9C"; // "예시"
	static const char *const kLockOptCaption = ICON_FK_ARROW_UP " \xEC\x98\x88\xEC\x8B\x9C \xEC\x88\x98\xEC\xB9\x98\xEC\x98\x88\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x98\xEB\xA9\xB4 \xEC\x9D\xB4 \xEC\x9E\x90\xEB\xA6\xAC\xEC\x97\x90 \xEB\x82\xB4 PC \xEC\x9D\x98 \xEC\x8B\xA4\xEC\xA0\x9C \xEA\xB0\x92\xEC\x9D\xB4 \xEB\x93\xA4\xEC\x96\xB4\xEC\x99\x80\xEC\x9A\x94"; // "↑ 예시 수치예요 — 구매하면 이 자리에 내 PC 의 실제 값이 들어와요"

	sherbet::begin_card("##optimize_lock");
	{
		sherbet_draw_lock_header(f);

		const sherbet::theme &t = sherbet::active_theme();
		ImDrawList *const dl = ImGui::GetWindowDrawList();
		const float value_x = 11.0f * ImGui::GetFontSize(); // 실제 탭과 같은 정렬 위치

		// 예시 패널 — 실제 카드보다 한 톤 죽여 "지금 내 값"으로 오해할 여지를 줄인다.
		const ImVec2 p0 = ImGui::GetCursorScreenPos();
		const float pw = ImMax(64.0f, ImGui::GetContentRegionAvail().x);
		const std::vector<sherbet::paid::stat_row> &rows = sherbet::paid::demo_optimize_rows();
		const float ph = ImGui::GetTextLineHeightWithSpacing() * static_cast<float>(rows.size()) + 20.0f;
		dl->AddRectFilled(p0, ImVec2(p0.x + pw, p0.y + ph), sherbet::with_alpha(t.bg1, 200), 12.0f);

		ImGui::Dummy(ImVec2(pw, 8.0f));
		ImGui::Indent(10.0f);
		for (const sherbet::paid::stat_row &r : rows)
			sherbet_stat_row(r.label, value_x, ImGui::ColorConvertU32ToFloat4(sherbet::with_alpha(t.text, 190)), r.value);
		ImGui::Unindent(10.0f);
		ImGui::Dummy(ImVec2(pw, 4.0f));

		// 패널 우상단 '예시' 배지 — 잘라낸 스크린샷만 봐도 예시라는 게 보여야 한다.
		{
			const ImVec2 ts = ImGui::CalcTextSize(kLockExample);
			const ImVec2 b1(p0.x + pw - 10.0f, p0.y + 10.0f + ts.y + 6.0f);
			const ImVec2 b0(b1.x - (ts.x + 16.0f), p0.y + 10.0f);
			dl->AddRectFilled(b0, b1, sherbet::with_alpha(t.bg0, 225), (b1.y - b0.y) * 0.5f);
			dl->AddText(ImVec2(b0.x + 8.0f, b0.y + 3.0f), sherbet::with_alpha(t.accent2, 255), kLockExample);
		}
		ImGui::TextDisabled("%s", kLockOptCaption);

		sherbet_draw_lock_footer(f);
	}
	sherbet::end_card();
}

// SHERBET: 「최적화」 탭 — **읽기 전용 상태판**이다. 토글도 슬라이더도 없다.
// 최적화는 이미 출하된 프리셋·효과로 걸려 있고, 이 탭은 그게 지금 실제로 적용돼 있다는
// 것을 구매자에게 보여 줄 뿐이다.
//
// ⚠️ **여기 나오는 값은 한 줄도 빠짐없이 런타임의 실제 상태에서 읽는다.** 하드코딩된
//    "적용됨" 문구도, 지어낸 숫자도 없다. 얻을 수 없는 값은 그럴듯하게 채우지 않고 그 줄을
//    통째로 뺀다 — 무슨 일이 있어도 초록불인 표시는 아무것도 알려주지 않는 표시다.
//
// 비용: 이 함수는 탭이 열려 있을 때만 호출된다. 프레임 통계도 ImGui 가 이미 매 프레임
// 유지하는 링버퍼를 읽을 뿐이라 우리가 따로 프레임마다 하는 일은 없다.
void reshade::runtime::draw_gui_optimize()
{
	ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.6f);
	ImGui::TextUnformatted(ICON_FK_DASHBOARD "  " "\xEC\xB5\x9C\xEC\xA0\x81\xED\x99\x94" /* 최적화 */);
	ImGui::PopFont();
	ImGui::Spacing();

	// ── 유료 기능 'optimize' ──────────────────────────────────────────────
	// 이 탭 전체가 상품이다. 잠겨 있으면 **레일 아이콘은 그대로 두고**(안 보이면 안 팔린다)
	// 탭 내용만 판매 카드로 바꾼다.
	// ⚠️ 잠긴 경로는 여기서 return 하므로 아래 실측 코드는 한 줄도 실행되지 않는다 —
	//    _gather_gpu_statistics 를 켜지도 않고(= GPU 타임스탬프 쿼리 비용도 안 낸다),
	//    프레임/후처리 비용을 계산하지도 않는다. "UI 만 가리고 일은 그대로"가 아니다.
	if (!sherbet::paid::show_real_stats(sherbet_feature_unlocked("optimize")))
	{
		if (const sherbet::paid::feature *const opt_f = sherbet::paid::find("optimize"))
		{
			sherbet_draw_optimize_lock_card(*opt_f);
			return;
		}
	}

	ImGui::TextWrapped("%s", "Sherbet \xEC\x9D\xB4 \xEC\xA7\x80\xEA\xB8\x88 \xEC\x8B\xA4\xEC\xA0\x9C\xEB\xA1\x9C \xEB\xAC\xB4\xEC\x97\x87\xEC\x9D\x84 \xEC\xA0\x81\xEC\x9A\xA9\xED\x95\x98\xEA\xB3\xA0 \xEC\x9E\x88\xEB\x8A\x94\xEC\xA7\x80 \xEB\xB3\xB4\xEC\x97\xAC\xEC\xA3\xBC\xEB\x8A\x94 \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94. \xEC\x97\xAC\xEA\xB8\xB0\xEC\x84\x9C \xEB\xB0\x94\xEA\xBE\xB8\xEB\x8A\x94 \xEA\xB1\xB4 \xEC\x97\x86\xEA\xB3\xA0, \xEC\x95\x84\xEB\x9E\x98 \xEC\x88\xAB\xEC\x9E\x90\xEB\x8A\x94 \xEC\xA0\x84\xEB\xB6\x80 \xEC\xA7\x80\xEA\xB8\x88 \xEB\x8F\x8C\xEC\x95\x84\xEA\xB0\x80\xEB\x8A\x94 \xEC\x83\x81\xED\x83\x9C\xEC\x97\x90\xEC\x84\x9C \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C \xEC\x9D\xBD\xEC\x96\xB4\xEC\x98\xB5\xEB\x8B\x88\xEB\x8B\xA4." /* Sherbet 이 지금 실제로 무엇을 적용하고 있는지 보여주는 화면이에요. 여기서 바꾸는 건 없고, 아래 숫자는 전부 지금 돌아가는 상태에서 그대로 읽어옵니다. */);
	ImGui::Spacing();

	// 기존 탭들이 쓰는 상태색 그대로
	// 고정 파스텔이었다 — 라이트 테마(딸기)의 흰 카드 위에서 대비가 무너진다.
	const ImVec4 col_ok   = sherbet::status_color(sherbet::status::good);
	const ImVec4 col_bad  = sherbet::status_color(sherbet::status::bad);
	const ImVec4 col_warn = sherbet::status_color(sherbet::status::warn);
	const ImVec4 col_val = ImGui::ColorConvertU32ToFloat4(sherbet::active_theme().text);

	// 라벨 폭에 맞춘 고정 정렬 위치(카드 폭이 달라져도 흔들리지 않는다)
	const float value_x = 11.0f * ImGui::GetFontSize();
	char buf[256];

	// 4Hz 표시 캐시. 숫자가 매 프레임 바뀌면 읽을 수가 없다.
	// (표시용 캐시일 뿐이라 함수 지역 static 으로 둔다 — 이 파일의 다른 탭들과 같은 방식)
	// 게임 중 통계(정렬 한 번)와 주사율 조회(드라이버 호출)도 같은 박자로만 한다.
	static float shown_fps = 0.0f, shown_ms = 0.0f;
	static sherbet::frametime::stats shown_stat;
	static bool shown_stat_ok = false;
	static int shown_hz = 0;
	static double last_sample = -1.0;
	if (const double now = ImGui::GetTime(); last_sample < 0.0 || now - last_sample >= 0.25)
	{
		last_sample = now;
		shown_fps = _imgui_context->IO.Framerate;
		shown_ms = shown_fps > 0.0f ? 1000.0f / shown_fps : 0.0f;
		shown_stat_ok = sherbet::frametime::compute(_sherbet_frames, shown_stat);
		shown_hz = sherbet_monitor_refresh_hz(get_hwnd());
	}

	// ── 지금 적용된 것 ────────────────────────────────────────────────────
	sherbet::begin_card("##opt_applied");
	{
		ImGui::TextUnformatted(ICON_FK_OK "  " "\xEC\xA7\x80\xEA\xB8\x88 \xEC\xA0\x81\xEC\x9A\xA9\xEB\x90\x9C \xEA\xB2\x83" /* 지금 적용된 것 */);
		ImGui::Spacing();

		// 프리셋 — _current_preset_path 그대로. 저장 안 된 변경이 있으면 그것도 표시한다.
		const std::string preset_name = _current_preset_path.stem().u8string();
		if (preset_name.empty())
		{
			sherbet_stat_row("\xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B" /* 프리셋 */, value_x, col_warn, "\xEC\x84\xA0\xED\x83\x9D \xEC\x95\x88 \xEB\x90\xA8" /* 선택 안 됨 */);
		}
		else
		{
			ImFormatString(buf, IM_ARRAYSIZE(buf), _preset_is_modified ? "%s  " "(\xEC\xA0\x80\xEC\x9E\xA5 \xEC\x95\x88 \xEB\x90\x9C \xEB\xB3\x80\xEA\xB2\xBD \xEC\x9E\x88\xEC\x9D\x8C)" /* (저장 안 된 변경 있음) */ : "%s", preset_name.c_str());
			sherbet_stat_row("\xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B" /* 프리셋 */, value_x, _preset_is_modified ? col_warn : col_ok, buf);
		}

		// 효과 전체 on/off — 이게 꺼져 있으면 아래 숫자가 다 무의미하므로 맨 위에 둔다.
		sherbet_stat_row("\xED\x9A\xA8\xEA\xB3\xBC" /* 효과 */, value_x, _effects_enabled ? col_ok : col_bad,
			_effects_enabled ? ICON_FK_OK "  " "\xEC\xBC\x9C\xEC\xA7\x90" /* 켜짐 */ : ICON_FK_CANCEL "  " "\xEA\xBA\xBC\xEC\xA7\x90" /* 꺼짐 */);

		// 활성 기법 수 — 목록에 실제로 보이는 것(숨김 아님 + 컴파일 성공)만 센다.
		size_t tech_total = 0, tech_on = 0;
		for (const technique &tech : _techniques)
		{
			if (tech.effect_index >= _effects.size())
				continue;
			if (tech.hidden || !_effects[tech.effect_index].compiled)
				continue;
			++tech_total;
			if (tech.enabled)
				++tech_on;
		}
		ImFormatString(buf, IM_ARRAYSIZE(buf), "%zu / %zu", tech_on, tech_total);
		sherbet_stat_row("\xED\x99\x9C\xEC\x84\xB1 \xED\x9A\xA8\xEA\xB3\xBC" /* 활성 효과 */, value_x, tech_on > 0 ? col_ok : col_warn, buf);

		// 효과 파일 — 로드된 개수, 건너뛴 개수(성능을 위해 미리 로드를 건너뛰는 옵션이 켜졌을 때)
		size_t fx_failed = 0, fx_skipped = 0;
		for (const effect &fx : _effects)
		{
			if (fx.skipped)
				++fx_skipped;
			else if (!fx.compiled)
				++fx_failed;
		}
		if (fx_skipped > 0)
			ImFormatString(buf, IM_ARRAYSIZE(buf), "%zu\xEA\xB0\x9C \xEB\xA1\x9C\xEB\x93\x9C \xC2\xB7 %zu\xEA\xB0\x9C \xEA\xB1\xB4\xEB\x84\x88\xEB\x9C\x80" /* %zu개 로드 · %zu개 건너뜀 */, _effects.size() - fx_skipped, fx_skipped);
		else
			ImFormatString(buf, IM_ARRAYSIZE(buf), "%zu\xEA\xB0\x9C \xEB\xA1\x9C\xEB\x93\x9C" /* %zu개 로드 */, _effects.size());
		sherbet_stat_row("\xED\x9A\xA8\xEA\xB3\xBC \xED\x8C\x8C\xEC\x9D\xBC" /* 효과 파일 */, value_x, col_val, buf);

		// 컴파일 상태 — 실패가 있으면 그걸 숨기지 않는다. 조용한 실패가 제일 나쁘다.
		if (is_loading())
		{
			sherbet_stat_row("\xEC\xBB\xB4\xED\x8C\x8C\xEC\x9D\xBC" /* 컴파일 */, value_x, col_warn, "\xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEB\x8A\x94 \xEC\xA4\x91" /* 불러오는 중 */);
		}
		else if ((!_last_reload_successful || fx_failed > 0) && !sherbet_fx_errors_matter())
		{
			// SHERBET: 실패한 효과를 지금 프리셋이 안 쓴다 — 숨기지는 않되 빨간색으로 겁주지 않는다.
			ImFormatString(buf, IM_ARRAYSIZE(buf), "%zu\xEA\xB0\x9C \xEC\x8B\xA4\xED\x8C\xA8 \xC2\xB7 \xEC\xA7\x80\xEA\xB8\x88 \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEC\x9D\x80 \xEC\x95\x88 \xEC\x8D\xA8\xEC\x84\x9C \xEB\xAC\xB4\xEC\x8B\x9C\xED\x95\xB4\xEB\x8F\x84 \xEB\x8F\xBC\xEC\x9A\x94" /* %zu개 실패 · 지금 프리셋은 안 써서 무시해도 돼요 */, fx_failed);
			sherbet_stat_row("\xEC\xBB\xB4\xED\x8C\x8C\xEC\x9D\xBC" /* 컴파일 */, value_x, col_val, buf);
		}
		else if (!_last_reload_successful || fx_failed > 0)
		{
			ImFormatString(buf, IM_ARRAYSIZE(buf), ICON_FK_CANCEL "  " "%zu\xEA\xB0\x9C \xEC\x8B\xA4\xED\x8C\xA8 \xE2\x80\x94 \xED\x99\x88 \xED\x83\xAD\xEC\x9D\x98 \xED\x9A\xA8\xEA\xB3\xBC \xEB\xAA\xA9\xEB\xA1\x9D\xEC\x97\x90\xEC\x84\x9C \xED\x99\x95\xEC\x9D\xB8\xED\x95\x98\xEC\x84\xB8\xEC\x9A\x94" /* %zu개 실패 — 홈 탭의 효과 목록에서 확인하세요 */, fx_failed);
			sherbet_stat_row("\xEC\xBB\xB4\xED\x8C\x8C\xEC\x9D\xBC" /* 컴파일 */, value_x, col_bad, buf);
		}
		else
		{
			sherbet_stat_row("\xEC\xBB\xB4\xED\x8C\x8C\xEC\x9D\xBC" /* 컴파일 */, value_x, col_ok, ICON_FK_OK "  " "\xEC\xA0\x95\xEC\x83\x81" /* 정상 */);
		}

		// 성능 모드 — ReShade 자체 옵션이고 최적화 관점에서 의미가 있으므로 노출한다.
		sherbet_stat_row("\xEC\x84\xB1\xEB\x8A\xA5 \xEB\xAA\xA8\xEB\x93\x9C" /* 성능 모드 */, value_x, _performance_mode ? col_ok : col_val,
			_performance_mode ? "\xEC\xBC\x9C\xEC\xA7\x90" /* 켜짐 */ : "\xEA\xBA\xBC\xEC\xA7\x90" /* 꺼짐 */);
	}
	sherbet::end_card();
	ImGui::Spacing();

	// ── 성능 ──────────────────────────────────────────────────────────────
	sherbet::begin_card("##opt_perf");
	{
		ImGui::TextUnformatted(ICON_FK_CHART_LINE "  " "\xEC\x84\xB1\xEB\x8A\xA5" /* 성능 */);
		ImGui::Spacing();

		// ImGui 가 **메뉴를 그리는 동안** 잰 값이다. 게임 중 숫자는 아래 「게임 중 프레임」 카드다.
		// (예전의 "최근 60프레임 최악" 은 ImGui 링이라 메뉴 열린 프레임만 들어 있었다 — 그래서 뺐다)
		ImFormatString(buf, IM_ARRAYSIZE(buf), "%.0f fps  ·  %.2f ms", static_cast<double>(shown_fps), static_cast<double>(shown_ms));
		sherbet_stat_row("\xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84" /* 프레임 */, value_x, col_val, buf);

		// 후처리 비용 — 켜져 있는 기법들의 이동평균 합. 기법을 끄면 그 값은 clear() 되므로
		// 꺼진 기법이 합계를 부풀리지 않는다.
		uint64_t cpu_ns = 0, gpu_ns = 0;
		if (!is_loading() && _effects_enabled)
		{
			for (const technique &tech : _techniques)
			{
				cpu_ns += tech.average_cpu_duration;
				gpu_ns += tech.average_gpu_duration;
			}
		}
		ImFormatString(buf, IM_ARRAYSIZE(buf), "%.3f ms", cpu_ns * 1e-6);
		sherbet_stat_row("\xED\x9B\x84\xEC\xB2\x98\xEB\xA6\xAC \xEB\xB9\x84\xEC\x9A\xA9 (CPU)" /* 후처리 비용 (CPU) */, value_x, col_val, buf);

		// GPU 시간은 타임스탬프 쿼리를 켜야 나온다. 아래 한 줄이 그걸 켜는데, 이 탭이
		// 열려 있는 동안에만 켜진다(_gather_gpu_statistics 는 매 프레임 false 로 리셋된다).
		// 쿼리 결과가 도착하기 전에는 0 이므로, 그때는 **줄 자체를 내보내지 않는다** —
		// 0.000 ms 라고 적으면 "공짜"라는 거짓말이 된다.
		_gather_gpu_statistics = true;
		if (gpu_ns != 0)
		{
			ImFormatString(buf, IM_ARRAYSIZE(buf), "%.3f ms", gpu_ns * 1e-6);
			sherbet_stat_row("\xED\x9B\x84\xEC\xB2\x98\xEB\xA6\xAC \xEB\xB9\x84\xEC\x9A\xA9 (GPU)" /* 후처리 비용 (GPU) */, value_x, col_val, buf);
		}
	}
	sherbet::end_card();
	ImGui::Spacing();

	// ── 효과별 비용 ───────────────────────────────────────────────────────
	// 위 총액을 효과별로 쪼갠다. "뭘 끄면 되나" 는 이 표가 답한다 — 끄는 건 홈 탭에서 한다
	// (여기엔 버튼이 없다. 판매자 결정: 상태판은 상태판으로 둔다).
	// GPU ms 는 _gather_gpu_statistics 가 켜진 뒤 몇 프레임 지나야 들어온다 — 그 전엔 CPU ms 로
	// 줄을 세우고 그렇다고 적는다. 0 을 "공짜" 로 보여주지 않는다.
	sherbet::begin_card("##opt_cost");
	{
		ImGui::TextUnformatted(ICON_FK_SLIDERS "  " "\xED\x9A\xA8\xEA\xB3\xBC\xEB\xB3\x84 \xEB\xB9\x84\xEC\x9A\xA9" /* 효과별 비용 */);
		ImGui::Spacing();

		struct cost_row { std::string name; float gpu_ms; float cpu_ms; };
		std::vector<cost_row> rows;
		if (!is_loading() && _effects_enabled)
		{
			for (const technique &tech : _techniques)
			{
				if (!tech.enabled || tech.hidden || tech.effect_index >= _effects.size() || !_effects[tech.effect_index].compiled)
					continue;
				const std::string_view label = tech.annotation_as_string("ui_label");
				rows.push_back({ std::string(label.empty() ? std::string_view(tech.name) : label), tech.average_gpu_duration * 1e-6f, tech.average_cpu_duration * 1e-6f });
			}
		}

		if (rows.empty())
		{
			ImGui::TextDisabled("%s", "\xEC\xBC\x9C\xEC\xA7\x84 \xED\x9A\xA8\xEA\xB3\xBC\xEA\xB0\x80 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94" /* 켜진 효과가 없어요 */);
		}
		else
		{
			const bool have_gpu = std::any_of(rows.begin(), rows.end(), [](const cost_row &r) { return r.gpu_ms > 0.0f; });
			std::sort(rows.begin(), rows.end(), [have_gpu](const cost_row &a, const cost_row &b) {
				return have_gpu ? a.gpu_ms > b.gpu_ms : a.cpu_ms > b.cpu_ms; });
			if (!have_gpu)
				ImGui::TextWrapped("%s", "GPU \xEC\x8B\x9C\xEA\xB0\x84\xEC\x9D\x80 \xEC\x9D\xB4 \xED\x83\xAD\xEC\x9D\x84 \xEC\x97\xB0 \xEB\x92\xA4 \xEB\xAA\x87 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\xA7\x80\xEB\x82\x98\xEC\x95\xBC \xEB\x93\xA4\xEC\x96\xB4\xEC\x99\x80\xEC\x9A\x94. \xEC\xBC\x9C\xEC\xA7\x84 \xED\x9A\xA8\xEA\xB3\xBC\xEB\xA7\x8C, \xEB\xB9\x84\xEC\x8B\xBC \xEC\x88\x9C\xEC\x84\x9C\xEC\x98\x88\xEC\x9A\x94." /* GPU 시간은 이 탭을 연 뒤 몇 프레임 지나야 들어와요. 켜진 효과만, 비싼 순서예요. */);

			const sherbet::theme &t = sherbet::active_theme();
			ImDrawList *const dl = ImGui::GetWindowDrawList();
			const float lh = ImGui::GetTextLineHeight();
			const float max_ms = ImMax(have_gpu ? rows[0].gpu_ms : rows[0].cpu_ms, 0.001f);
			const float bar_w = ImMax(40.0f, ImGui::GetContentRegionAvail().x - value_x - 7.0f * ImGui::GetFontSize());
			const int shown = ImMin(static_cast<int>(rows.size()), 16);
			for (int i = 0; i < shown; ++i)
			{
				const cost_row &r = rows[i];
				const float ms = have_gpu ? r.gpu_ms : r.cpu_ms;
				const ImVec2 rp = ImGui::GetCursorScreenPos();
				// 이름은 값 자리 앞에서 잘라 그린다 — 긴 이름이 막대 위로 넘치지 않게
				const ImVec4 clip(rp.x, rp.y, rp.x + value_x - 8.0f, rp.y + lh);
				dl->AddText(nullptr, 0.0f, rp, t.text_dim, r.name.c_str(), nullptr, 0.0f, &clip);
				dl->AddRectFilled(ImVec2(rp.x + value_x, rp.y + lh * 0.2f), ImVec2(rp.x + value_x + bar_w * (ms / max_ms), rp.y + lh * 0.8f), sherbet::with_alpha(t.accent, 200), 3.0f);
				ImFormatString(buf, IM_ARRAYSIZE(buf), have_gpu ? "%.3f ms" : "%.3f ms CPU", static_cast<double>(ms));
				dl->AddText(ImVec2(rp.x + value_x + bar_w + 8.0f, rp.y), t.text, buf);
				ImGui::Dummy(ImVec2(0.0f, lh + 3.0f));
			}
			if (static_cast<int>(rows.size()) > shown)
			{
				ImFormatString(buf, IM_ARRAYSIZE(buf), "+ %d\xEA\xB0\x9C \xEB\x8D\x94" /* + %d개 더 */, static_cast<int>(rows.size()) - shown);
				ImGui::TextDisabled("%s", buf);
			}
		}
	}
	sherbet::end_card();
	ImGui::Spacing();

	// ── 게임 중 프레임 ────────────────────────────────────────────────────
	// 위 「성능」의 fps 는 메뉴를 그리는 동안의 값이다. 이 카드는 반대로 **메뉴가 닫힌 동안**
	// 런타임이 모아 둔 프레임(runtime.cpp on_present 의 링)만 본다 — "메뉴 열면 멀쩡한데
	// 게임하면 렉 걸려요" 에 답하는 건 이쪽이다.
	sherbet::begin_card("##opt_frames");
	{
		ImGui::TextUnformatted(ICON_FK_PLAY "  " "\xEA\xB2\x8C\xEC\x9E\x84 \xEC\xA4\x91 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84" /* 게임 중 프레임 */);
		ImGui::Spacing();

		if (!shown_stat_ok)
		{
			// 표본이 모자라면 숫자를 내지 않는다. 대여섯 프레임·4초로 낸 1% low 는 거짓말이다.
			ImGui::TextWrapped("\xEC\xA7\x80\xEA\xB8\x88\xEA\xB9\x8C\xEC\xA7\x80 %.0f\xEC\xB4\x88  \xC2\xB7  %zu\xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xE2\x80\x94\xEB\xA9\x94\xEB\x89\xB4\xEB\xA5\xBC \xEB\x8B\xAB\xEA\xB3\xA0 30\xEC\xB4\x88\xEC\xAF\xA4 \xED\x94\x8C\xEB\xA0\x88\xEC\x9D\xB4\xED\x95\x9C \xEB\x92\xA4 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x97\xB4\xEC\x96\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94. \xEB\xA9\x94\xEB\x89\xB4\xEA\xB0\x80 \xEB\x8B\xAB\xED\x9E\x8C \xEB\x8F\x99\xEC\x95\x88\xEC\x9D\x98 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xEB\xA7\x8C \xEC\x85\x89\xEB\x8B\x88\xEB\x8B\xA4." /* 지금까지 %.0f초 · %zu프레임 — 메뉴를 닫고 30초쯤 플레이한 뒤 다시 열어 주세요. 메뉴가 닫힌 동안의 프레임만 셉니다. */, static_cast<double>(shown_stat.seconds), shown_stat.frames);
		}
		else
		{
			// 「30초」 같은 고정 문구를 쓰지 않는다 — 링이 실제로 덮는 시간을 찍는다(fps 에 따라 다르다).
			ImFormatString(buf, IM_ARRAYSIZE(buf), "%.1f\xEC\xB4\x88  \xC2\xB7  %zu\xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84" /* %.1f초 · %zu프레임 */, static_cast<double>(shown_stat.seconds), shown_stat.frames);
			sherbet_stat_row("\xEC\xB8\xA1\xEC\xA0\x95 \xEA\xB5\xAC\xEA\xB0\x84" /* 측정 구간 */, value_x, col_val, buf);

			ImFormatString(buf, IM_ARRAYSIZE(buf), "%.0f fps", static_cast<double>(shown_stat.avg_fps));
			sherbet_stat_row("\xED\x8F\x89\xEA\xB7\xA0" /* 평균 */, value_x, col_val, buf);

			// 평균의 절반 밑이면 "평균은 좋은데 끊긴다" 는 뜻이다.
			ImFormatString(buf, IM_ARRAYSIZE(buf), "%.0f fps", static_cast<double>(shown_stat.low1_fps));
			sherbet_stat_row("1% low", value_x, shown_stat.low1_fps < shown_stat.avg_fps * 0.5f ? col_warn : col_val, buf);

			// 끊김 = 중앙값의 2배를 넘은 프레임. 0.5% 를 넘으면 눈에 띄는 수준이다.
			ImFormatString(buf, IM_ARRAYSIZE(buf), "%zu\xED\x9A\x8C  \xC2\xB7  \xEC\xB5\x9C\xEC\x95\x85 %.1f ms" /* %zu회 · 최악 %.1f ms */, shown_stat.stutters, static_cast<double>(shown_stat.worst_ms));
			sherbet_stat_row("\xEB\x81\x8A\xEA\xB9\x80" /* 끊김 */, value_x, shown_stat.stutters * 200 > shown_stat.frames ? col_warn : col_val, buf);
			// SHERBET: "최악이 뭐예요" 문의(티켓 사용법·화면 표시 — 예전 "최근 60프레임 최악" 표시). 값 위에 올리면 설명.
			ImGui::SetItemTooltip("%s", "\xEA\xB2\x8C\xEC\x9E\x84 \xEC\xA4\x91 \xEA\xB0\x80\xEC\x9E\xA5 \xEC\x98\xA4\xEB\x9E\x98 \xEA\xB1\xB8\xEB\xA6\xB0 \xED\x95\x9C \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xEC\x9D\x98 \xEC\x8B\x9C\xEA\xB0\x84\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94. \xED\x81\xB4\xEC\x88\x98\xEB\xA1\x9D \xEA\xB7\xB8 \xEC\x88\x9C\xEA\xB0\x84 \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\xB4 \xEB\x9A\x9D \xEB\x81\x8A\xEA\xB2\xA8 \xEB\xB3\xB4\xEC\x97\xAC\xEC\x9A\x94."); // "게임 중 가장 오래 걸린 한 프레임의 시간이에요. 클수록 그 순간 화면이 뚝 끊겨 보여요."
		}
	}
	sherbet::end_card();
	ImGui::Spacing();

	// ── 프레임 상한 ───────────────────────────────────────────────────────
	// "왜 이 숫자인가" 에 답하는 카드. 실측 셋(주사율·SyncInterval·게임 중 fps)을 먼저 놓고,
	// 판정은 그 셋의 해석으로만 한 줄 붙인다. 못 읽은 값은 줄을 뺀다 — 지어내지 않는다.
	// ⚠️ 판정에 평탄도를 AND 로 거는 이유는 sherbet_frametime.hpp 머리 주석 참조
	//    (GPU 바운드 72 도 144 의 절반이다).
	sherbet::begin_card("##opt_cap");
	{
		ImGui::TextUnformatted(ICON_FK_BOLT "  " "\xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\x83\x81\xED\x95\x9C" /* 프레임 상한 */);
		ImGui::Spacing();

		if (shown_hz > 0)
		{
			ImFormatString(buf, IM_ARRAYSIZE(buf), "%d Hz", shown_hz);
			sherbet_stat_row("\xEB\xAA\xA8\xEB\x8B\x88\xED\x84\xB0 \xEC\xA3\xBC\xEC\x82\xAC\xEC\x9C\xA8" /* 모니터 주사율 */, value_x, col_val, buf);
		}

		// 게임이 Present 에 넘긴 값 그대로다 — 인게임 설정이 아니라 실제로 넘어온 값.
		// ⚠️ 드라이버(NVIDIA 제어판)가 수직동기를 강제하면 게임은 여전히 0 을 넘기고 드라이버가
		//    알아서 기다린다. 그 경우 여기는 "꺼짐" 인데 프레임은 주사율에 붙는다 — 아래 판정이
		//    '다른 상한' 으로 잡고 문구에 제어판 수직 동기를 넣어 둔 이유다.
		const unsigned int sync = _sherbet_present_sync_interval;
		const bool sync_known = sync != sherbet::frametime::kSyncUnknown;
		if (sync_known && sync == 0)
		{
			sherbet_stat_row("\xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0" /* 수직동기 */, value_x, col_val, "\xEA\xBA\xBC\xEC\xA7\x90" /* 꺼짐 */);
		}
		else if (sync_known)
		{
			ImFormatString(buf, IM_ARRAYSIZE(buf), "\xEC\xBC\x9C\xEC\xA7\x90  (SyncInterval %u)" /* 켜짐 (SyncInterval %u) */, sync);
			sherbet_stat_row("\xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0" /* 수직동기 */, value_x, col_val, buf);
		}

		if (shown_stat_ok)
		{
			const sherbet::frametime::diagnosis d = sherbet::frametime::diagnose(shown_stat, shown_hz, sync);
			const double dev = static_cast<double>(shown_stat.iqr_ratio) * 100.0; // 편차(%) — 판정 근거를 같이 보여준다
			const auto say = [](const ImVec4 &col, const char *fmt, auto... args)
			{
				ImGui::PushStyleColor(ImGuiCol_Text, col);
				ImGui::TextWrapped(fmt, args...);
				ImGui::PopStyleColor();
			};
			ImGui::Spacing();
			switch (d.verdict)
			{
			case sherbet::frametime::cap::none:
				say(col_ok, "\xEC\x83\x81\xED\x95\x9C\xEC\x97\x90 \xEB\xAC\xB6\xEC\x97\xAC \xEC\x9E\x88\xEC\xA7\x80 \xEC\x95\x8A\xEC\x95\x84\xEC\x9A\x94 \xE2\x80\x94 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xEC\x9D\xB4 \xEB\xB6\x80\xED\x95\x98\xEC\x97\x90 \xEB\x94\xB0\xEB\x9D\xBC \xEC\x9B\x80\xEC\xA7\x81\xEC\x97\xAC\xEC\x9A\x94 (\xED\x8E\xB8\xEC\xB0\xA8 %.1f%%)." /* 상한에 묶여 있지 않아요 — 프레임이 부하에 따라 움직여요 (편차 %.1f%%). */, dev);
				break;
			case sherbet::frametime::cap::vsync:
				say(col_val, "\xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0\xEA\xB0\x80 \xEC\xBC\x9C\xEC\xA0\xB8 \xEC\x9E\x88\xEA\xB3\xA0 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xEC\x9D\xB4 \xEC\xA3\xBC\xEC\x82\xAC\xEC\x9C\xA8 %.0f \xEC\x97\x90 \xEB\xB6\x99\xEC\x96\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\x9D\xB4 \xEB\xAA\xA8\xEB\x8B\x88\xED\x84\xB0\xEA\xB0\x80 \xEB\xB3\xB4\xEC\x97\xAC\xEC\xA4\x84 \xEC\x88\x98 \xEC\x9E\x88\xEB\x8A\x94 \xEC\xB5\x9C\xEB\x8C\x80\xEC\x98\x88\xEC\x9A\x94." /* 수직동기가 켜져 있고 프레임이 주사율 %.0f 에 붙어 있어요 — 이 모니터가 보여줄 수 있는 최대예요. */, static_cast<double>(d.target_fps));
				break;
			case sherbet::frametime::cap::vsync_divided:
				// 판매자가 처음 본 증상 그대로 — 144 를 못 지켜 72 로 반토막.
				say(col_warn, "\xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0\xEA\xB0\x80 \xEC\xBC\x9C\xEC\xA0\xB8 \xEC\x9E\x88\xEA\xB3\xA0 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xEC\x9D\xB4 \xEC\xA3\xBC\xEC\x82\xAC\xEC\x9C\xA8\xEC\x9D\x98 1/%d (%.0f) \xEC\x97\x90 \xEB\xB6\x99\xEC\x96\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94. \xEA\xB2\x8C\xEC\x9E\x84\xEC\x9D\xB4 %d \xEB\xA5\xBC \xEB\xAA\xBB \xEC\xA7\x80\xED\x82\xA4\xEB\xA9\xB4 \xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0\xEA\xB0\x80 \xEC\x9D\xB4\xEB\xA0\x87\xEA\xB2\x8C \xEB\x82\x98\xEB\x88\xA0 \xEB\x96\xA8\xEC\x96\xB4\xEB\x9C\xA8\xEB\xA0\xA4\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB2\x8C\xEC\x9E\x84 \xEA\xB7\xB8\xEB\x9E\x98\xED\x94\xBD \xEC\x84\xA4\xEC\xA0\x95\xEC\x97\x90\xEC\x84\x9C \xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0\xEB\xA5\xBC \xEB\x81\x84\xEB\xA9\xB4 \xED\x92\x80\xEB\xA0\xA4\xEC\x9A\x94." /* 수직동기가 켜져 있고 프레임이 주사율의 1/%d (%.0f) 에 붙어 있어요. 게임이 %d 를 못 지키면 수직동기가 이렇게 나눠 떨어뜨려요 — 게임 그래픽 설정에서 수직동기를 끄면 풀려요. */,
					d.divisor, static_cast<double>(d.target_fps), static_cast<int>(d.target_fps * static_cast<float>(d.divisor) + 0.5f));
				break;
			case sherbet::frametime::cap::vsync_other:
				say(col_warn, "\xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0\xEA\xB0\x80 \xEC\xBC\x9C\xEC\xA0\xB8 \xEC\x9E\x88\xEA\xB3\xA0 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xEC\x9D\xB4 %.0f \xEC\x97\x90 \xED\x8F\x89\xED\x8F\x89\xED\x95\x98\xEA\xB2\x8C \xEB\xB6\x99\xEC\x96\xB4 \xEC\x9E\x88\xEB\x8A\x94\xEB\x8D\xB0(\xED\x8E\xB8\xEC\xB0\xA8 %.1f%%) \xEC\xA3\xBC\xEC\x82\xAC\xEC\x9C\xA8\xEA\xB3\xBC\xEB\x8A\x94 \xEC\x95\x88 \xEB\xA7\x9E\xEC\x95\x84\xEC\x9A\x94 \xE2\x80\x94 \xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0 \xEB\xA7\x90\xEA\xB3\xA0 \xEB\x8B\xA4\xEB\xA5\xB8 \xEC\x83\x81\xED\x95\x9C(\xEB\x93\x9C\xEB\x9D\xBC\xEC\x9D\xB4\xEB\xB2\x84 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\xA0\x9C\xED\x95\x9C\xC2\xB7\xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\x83\x9D\xEC\x84\xB1 \xEB\xAA\xA9\xED\x91\x9C\xEC\xB9\x98)\xEC\x9D\xB4 \xEB\x8D\x94 \xEB\x82\xAE\xEA\xB2\x8C \xEA\xB1\xB8\xEB\xA0\xA4 \xEC\x9E\x88\xEC\x9D\x84 \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94." /* 수직동기가 켜져 있고 프레임이 %.0f 에 평평하게 붙어 있는데(편차 %.1f%%) 주사율과는 안 맞아요 — 수직동기 말고 다른 상한(드라이버 프레임 제한·프레임 생성 목표치)이 더 낮게 걸려 있을 수 있어요. */, static_cast<double>(d.fps), dev);
				break;
			case sherbet::frametime::cap::other:
				// 판매자의 진짜 원인이 이 칸이었다 — 수직동기는 꺼져 있고 프레임 생성 목표치 142÷2.
				if (sync_known)
					say(col_warn, "\xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0\xEB\x8A\x94 \xEA\xBA\xBC\xEC\xA0\xB8 \xEC\x9E\x88\xEB\x8A\x94\xEB\x8D\xB0 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xEC\x9D\xB4 %.0f \xEC\x97\x90 \xEB\xB6\x99\xEC\x96\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94(\xED\x8E\xB8\xEC\xB0\xA8 %.1f%%) \xE2\x80\x94 NVIDIA \xEC\xA0\x9C\xEC\x96\xB4\xED\x8C\x90(\xEC\x88\x98\xEC\xA7\x81 \xEB\x8F\x99\xEA\xB8\xB0\xC2\xB7\xEC\xB5\x9C\xEB\x8C\x80 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\x86\x8D\xEB\x8F\x84), \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\x83\x9D\xEC\x84\xB1 \xEB\xAA\xA9\xED\x91\x9C\xEC\xB9\x98, \xEC\x9D\xB8\xEA\xB2\x8C\xEC\x9E\x84 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\xA0\x9C\xED\x95\x9C\xEC\x9D\x84 \xED\x99\x95\xEC\x9D\xB8\xED\x95\xB4 \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94." /* 수직동기는 꺼져 있는데 프레임이 %.0f 에 붙어 있어요(편차 %.1f%%) — NVIDIA 제어판(수직 동기·최대 프레임 속도), 프레임 생성 목표치, 인게임 프레임 제한을 확인해 보세요. */, static_cast<double>(d.fps), dev);
				else
					say(col_warn, "\xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xEC\x9D\xB4 %.0f \xEC\x97\x90 \xEB\xB6\x99\xEC\x96\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94(\xED\x8E\xB8\xEC\xB0\xA8 %.1f%%) \xE2\x80\x94 \xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0\xC2\xB7\xEB\x93\x9C\xEB\x9D\xBC\xEC\x9D\xB4\xEB\xB2\x84 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\xA0\x9C\xED\x95\x9C\xC2\xB7\xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\x83\x9D\xEC\x84\xB1 \xEB\xAA\xA9\xED\x91\x9C\xEC\xB9\x98\xEB\xA5\xBC \xED\x99\x95\xEC\x9D\xB8\xED\x95\xB4 \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94." /* 프레임이 %.0f 에 붙어 있어요(편차 %.1f%%) — 수직동기·드라이버 프레임 제한·프레임 생성 목표치를 확인해 보세요. */, static_cast<double>(d.fps), dev);
				break;
			default:
				break;
			}
		}
	}
	sherbet::end_card();
	ImGui::Spacing();

	// ── 출력 ──────────────────────────────────────────────────────────────
	sherbet::begin_card("##opt_output");
	{
		ImGui::TextUnformatted(ICON_FK_ADJUST "  " "\xEC\xB6\x9C\xEB\xA0\xA5" /* 출력 */);
		ImGui::Spacing();

		if (_width != 0 && _height != 0)
		{
			ImFormatString(buf, IM_ARRAYSIZE(buf), "%u x %u", _width, _height);
			sherbet_stat_row("\xEC\xB6\x9C\xEB\xA0\xA5 \xED\x95\xB4\xEC\x83\x81\xEB\x8F\x84" /* 출력 해상도 */, value_x, col_val, buf);
		}

		// 효과가 실제로 처리되는 해상도가 출력과 다를 때만(해상도 스케일 등) 따로 보여준다.
		if (!_effect_permutations.empty() &&
			_effect_permutations[0].width != 0 &&
			(_effect_permutations[0].width != _width || _effect_permutations[0].height != _height))
		{
			ImFormatString(buf, IM_ARRAYSIZE(buf), "%u x %u", _effect_permutations[0].width, _effect_permutations[0].height);
			sherbet_stat_row("\xED\x9A\xA8\xEA\xB3\xBC \xEC\xB2\x98\xEB\xA6\xAC \xED\x95\xB4\xEC\x83\x81\xEB\x8F\x84" /* 효과 처리 해상도 */, value_x, col_val, buf);
		}

		if (_back_buffer_format != api::format::unknown)
		{
			const char *fmt_name = nullptr;
			switch (_back_buffer_format)
			{
			case api::format::r8g8b8a8_unorm: fmt_name = "R8G8B8A8"; break;
			case api::format::r8g8b8a8_unorm_srgb: fmt_name = "R8G8B8A8 sRGB"; break;
			case api::format::b8g8r8a8_unorm: fmt_name = "B8G8R8A8"; break;
			case api::format::b8g8r8a8_unorm_srgb: fmt_name = "B8G8R8A8 sRGB"; break;
			case api::format::r10g10b10a2_unorm: fmt_name = "R10G10B10A2"; break;
			case api::format::r16g16b16a16_float: fmt_name = "R16G16B16A16F"; break;
			default: break;
			}
			const bool hdr = _back_buffer_color_space == api::color_space::hdr10_pq || _back_buffer_format == api::format::r16g16b16a16_float;
			if (fmt_name != nullptr)
				ImFormatString(buf, IM_ARRAYSIZE(buf), hdr ? "%s (%u bpc) · HDR" : "%s (%u bpc)", fmt_name, api::format_bit_depth(_back_buffer_format));
			else
				ImFormatString(buf, IM_ARRAYSIZE(buf), hdr ? "Format %u (%u bpc) · HDR" : "Format %u (%u bpc)",
					static_cast<unsigned int>(_back_buffer_format), api::format_bit_depth(_back_buffer_format));
			sherbet_stat_row("\xEB\xB0\xB1\xEB\xB2\x84\xED\x8D\xBC \xED\x98\x95\xEC\x8B\x9D" /* 백버퍼 형식 */, value_x, col_val, buf);
		}

		const char *api_name = nullptr;
		switch (_device->get_api())
		{
		case api::device_api::d3d9: api_name = "Direct3D 9"; break;
		case api::device_api::d3d10: api_name = "Direct3D 10"; break;
		case api::device_api::d3d11: api_name = "Direct3D 11"; break;
		case api::device_api::d3d12: api_name = "Direct3D 12"; break;
		case api::device_api::opengl: api_name = "OpenGL"; break;
		case api::device_api::vulkan: api_name = "Vulkan"; break;
		}
		if (api_name != nullptr)
			sherbet_stat_row("\xEA\xB7\xB8\xEB\x9E\x98\xED\x94\xBD API" /* 그래픽 API */, value_x, col_val, api_name);
	}
	sherbet::end_card();
}

// SHERBET: 「엔진룸」 탭 — Sherbet 이 매 프레임 하는 일을 3D 로. 데이터 출처와 계약은
// sherbet_engine.hpp 머리 주석. 여기는 그리기와 입력뿐이다.
//
// ⚠️ **탭이 열려 있을 때만 돈다.** 이 함수는 탭 switch 에서만 불리고, 성운 리드백은 여기서
//    세우는 _sherbet_engine_wanted 로만 켜진다. 닫으면 다음 프레임부터 복사도 입자도 없다.
// ⚠️ 잠긴 경로는 최적화 탭과 같은 판매 카드를 보여주고 **런타임 필드를 한 개도 읽지 않는다** —
//    _sherbet_engine_wanted 도 안 세우므로 리드백이 켜지지 않는다.
// ⚠️ 판정(프레임 상한)의 정렬은 4Hz 캐시로만 — 매 프레임 8192개를 정렬하지 않는다.
void reshade::runtime::draw_gui_engine()
{
	using namespace sherbet::engine;

	ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.6f);
	ImGui::TextUnformatted(ICON_FK_BOLT "  " "\xEC\x97\x94\xEC\xA7\x84\xEB\xA3\xB8" /* 엔진룸 */);
	ImGui::PopFont();
	ImGui::Spacing();

	if (!sherbet::paid::show_real_stats(sherbet_feature_unlocked("optimize")))
	{
		if (const sherbet::paid::feature *const opt_f = sherbet::paid::find("optimize"))
		{
			sherbet_draw_optimize_lock_card(*opt_f);
			return;
		}
	}

	_sherbet_engine_wanted = true;  // 다음 프레임에 성운 리드백을 건다
	_gather_gpu_statistics = true;  // 고리 크기 = GPU ms

	ImGui::TextWrapped("%s", "Sherbet \xEC\x9D\xB4 \xEC\xA7\x80\xEA\xB8\x88 \xEC\x9D\xB4 PC \xEC\x97\x90\xEC\x84\x9C \xEB\xA7\xA4 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xED\x95\x98\xEB\x8A\x94 \xEC\x9D\xBC\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94. \xEC\xA0\x84\xEB\xB6\x80 \xEC\x8B\xA4\xEC\xB8\xA1\xEC\x9D\xB4\xEA\xB3\xA0, \xEC\x9D\xB4 \xED\x83\xAD\xEC\x9D\x84 \xEB\x8B\xAB\xEC\x9C\xBC\xEB\xA9\xB4 \xEA\xB7\xB8\xEB\xA6\xAC\xEC\xA7\x80\xEB\x8F\x84 \xEC\x9E\xAC\xEC\xA7\x80\xEB\x8F\x84 \xEC\x95\x8A\xEC\x95\x84\xEC\x9A\x94." /* Sherbet 이 지금 이 PC 에서 매 프레임 하는 일이에요. 전부 실측이고, 이 탭을 닫으면 그리지도 재지도 않아요. */);
	ImGui::Spacing();

	const sherbet::theme &t = sherbet::active_theme();
	const ImGuiIO &io = ImGui::GetIO();
	const double now_d = ImGui::GetTime();
	const float now = static_cast<float>(now_d);
	const float line_h = ImGui::GetTextLineHeight();

	// 다시 열었으면 입자를 비운다 — 닫혀 있던 동안의 프레임은 여기 없다.
	if (_frame_count != _sherbet_engine_last_drawn + 1)
		_sherbet_engine_particles.clear();
	_sherbet_engine_last_drawn = _frame_count;
	// 이 프레임의 입자. 오버레이가 열려 있어도 프레임은 흐르므로 그대로 실측이다.
	_sherbet_engine_particles.spawn(now, std::chrono::duration<float, std::milli>(_last_frame_duration).count());
	_sherbet_engine_particles.prune(now);

	// ── 캔버스 + 입력 ─────────────────────────────────────────────────────
	const float legend_h = ImGui::GetTextLineHeightWithSpacing() * 3.0f + 12.0f;
	const ImVec2 c0 = ImGui::GetCursorScreenPos();
	const float cw = ImMax(64.0f, ImGui::GetContentRegionAvail().x);
	const float ch = ImMax(240.0f, ImGui::GetContentRegionAvail().y - legend_h);
	const ImVec2 c1(c0.x + cw, c0.y + ch);

	ImGui::InvisibleButton("##engine_canvas", ImVec2(cw, ch), ImGuiButtonFlags_MouseButtonLeft);
	ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY); // 휠을 가져간다 — 안 그러면 확대하면서 창까지 스크롤된다
	const bool hovered = ImGui::IsItemHovered();
	if (ImGui::IsItemActive() && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f))
		_sherbet_engine_cam.orbit(io.MouseDelta.x, io.MouseDelta.y);
	if (hovered && io.MouseWheel != 0.0f)
		_sherbet_engine_cam.zoom(io.MouseWheel);
	if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
		_sherbet_engine_cam.reset();
	_sherbet_engine_cam.spin(io.DeltaTime);

	ImDrawList *const dl = ImGui::GetWindowDrawList();
	dl->PushClipRect(c0, c1, true);
	dl->AddRectFilled(c0, c1, sherbet::with_alpha(t.bg0, 235), 12.0f);

	const camera &cam = _sherbet_engine_cam;
	const viewport vp { (c0.x + c1.x) * 0.5f, (c0.y + c1.y) * 0.5f + ch * 0.04f, ch * 0.5f };
	const ImU32 col_warn = ImGui::ColorConvertFloat4ToU32(sherbet::status_color(sherbet::status::warn));
	const ImU32 col_bad = ImGui::ColorConvertFloat4ToU32(sherbet::status_color(sherbet::status::bad));
	const ImU32 col_ok = ImGui::ColorConvertFloat4ToU32(sherbet::status_color(sherbet::status::good));

	// 월드 → 화면. 카메라 뒤면 false(그리지 않는다).
	const auto proj = [&](vec3 p, ImVec2 &out, float &sc) -> bool {
		float d;
		return project(cam, p, vp, out.x, out.y, d, sc);
	};
	const auto text_centered = [&](const ImVec2 &at, ImU32 col, const char *s) {
		const ImVec2 ts = ImGui::CalcTextSize(s);
		dl->AddText(ImVec2(at.x - ts.x * 0.5f, at.y), col, s);
	};

	ImVec2 sp; float sc;

	// ── 성운: 지금 화면의 색 (뒤에 깐다) ──────────────────────────────────
	{
		const float hs = kNebulaSize * 0.5f;
		const vec3 corners[8] = {
			{ -hs, kNebulaCenterY - hs, -hs }, { hs, kNebulaCenterY - hs, -hs }, { -hs, kNebulaCenterY + hs, -hs }, { hs, kNebulaCenterY + hs, -hs },
			{ -hs, kNebulaCenterY - hs,  hs }, { hs, kNebulaCenterY - hs,  hs }, { -hs, kNebulaCenterY + hs,  hs }, { hs, kNebulaCenterY + hs,  hs } };
		static const int edges[12][2] = { { 0, 1 }, { 1, 3 }, { 3, 2 }, { 2, 0 }, { 4, 5 }, { 5, 7 }, { 7, 6 }, { 6, 4 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
		ImVec2 pc[8]; bool ok[8];
		for (int i = 0; i < 8; ++i)
			ok[i] = proj(corners[i], pc[i], sc);
		for (const int (&e)[2] : edges)
			if (ok[e[0]] && ok[e[1]])
				dl->AddLine(pc[e[0]], pc[e[1]], sherbet::with_alpha(t.text_dim, 55), 1.0f);

		// 효과 전(회색) 먼저, 효과 후(색) 위에. 점 크기는 거리에 따라 1~2.5px.
		const auto cloud = [&](const std::vector<float> &pts, std::size_t n, bool gray, ImU32 alpha) {
			for (std::size_t i = 0; i < n; ++i)
			{
				const float r = pts[i * 3], g = pts[i * 3 + 1], b = pts[i * 3 + 2];
				if (!proj(nebula_pos(r, g, b), sp, sc))
					continue;
				const float s = ImClamp(sc * 0.018f, 0.75f, 2.5f);
				ImU32 col;
				if (gray)
				{
					const int l = static_cast<int>((0.299f * r + 0.587f * g + 0.114f * b) * 255.0f);
					col = IM_COL32(l, l, l, alpha);
				}
				else
				{
					col = IM_COL32(static_cast<int>(r * 255.0f), static_cast<int>(g * 255.0f), static_cast<int>(b * 255.0f), alpha);
				}
				dl->AddRectFilled(ImVec2(sp.x - s, sp.y - s), ImVec2(sp.x + s, sp.y + s), col);
			}
		};
		const bool has_pre = _effects_enabled && _sherbet_engine_pre_n > 0;
		if (has_pre)
			cloud(_sherbet_engine_pre, _sherbet_engine_pre_n, true, 70);
		cloud(_sherbet_engine_post, _sherbet_engine_post_n, false, 210);

		if (proj({ -hs, kNebulaCenterY + hs + 0.15f, -hs }, sp, sc))
		{
			dl->AddText(ImVec2(sp.x, sp.y - line_h * (has_pre ? 2.0f : 1.0f)), sherbet::with_alpha(t.text, 210), "\xEC\xA7\x80\xEA\xB8\x88 \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\x98 \xEC\x83\x89" /* 지금 화면의 색 */);
			if (has_pre)
				dl->AddText(ImVec2(sp.x, sp.y - line_h), sherbet::with_alpha(t.text_dim, 210), "\xED\x9A\x8C\xEC\x83\x89 = \xED\x9A\xA8\xEA\xB3\xBC \xEC\xA0\x84" /* 회색 = 효과 전 */);
		}
	}

	// ── 바닥: 최근 게임 중 프레임 시간 ────────────────────────────────────
	{
		constexpr int kBuckets = 96;
		float wf[kBuckets];
		const int nb = waveform(_sherbet_frames, kBuckets, wf);
		ImVec2 a, b;
		if (proj({ kPipeStart, kFloorY, 0.0f }, a, sc) && proj({ kPipeEnd, kFloorY, 0.0f }, b, sc))
			dl->AddLine(a, b, sherbet::with_alpha(t.text_dim, 90), 1.0f);
		if (nb > 0)
		{
			// 높이 기준: 칸 최대값 중 가장 작은 것(= 평소 프레임)의 4배가 천장. 끊김이 산처럼 솟는다.
			float ref = wf[0];
			for (int i = 1; i < nb; ++i)
				ref = ImMin(ref, wf[i]);
			if (ref <= 0.0f)
				ref = 1.0f;
			ImVec2 prev; bool prev_ok = false;
			for (int i = 0; i < nb; ++i)
			{
				const float x = kPipeStart + (kPipeEnd - kPipeStart) * (static_cast<float>(i) / static_cast<float>(nb - 1));
				const float h = ImClamp(wf[i] / (ref * 4.0f), 0.0f, 1.0f) * kFloorHeight;
				const bool spike = h > kFloorHeight * 0.5f;
				const bool ok = proj({ x, kFloorY + h, 0.0f }, sp, sc);
				if (ok && prev_ok)
					dl->AddLine(prev, sp, sherbet::with_alpha(spike ? col_warn : t.accent2, 200), 1.5f);
				if (ok && spike && proj({ x, kFloorY, 0.0f }, a, sc))
					dl->AddLine(a, sp, sherbet::with_alpha(col_warn, 90), 1.0f);
				prev = sp; prev_ok = ok;
			}
		}
		if (proj({ kPipeStart, kFloorY - 0.35f, 0.0f }, sp, sc))
			dl->AddText(sp, sherbet::with_alpha(t.text_dim, 200), nb > 0
				? "\xEC\xB5\x9C\xEA\xB7\xBC \xEA\xB2\x8C\xEC\x9E\x84 \xEC\xA4\x91 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\x8B\x9C\xEA\xB0\x84" /* 최근 게임 중 프레임 시간 */
				: "\xEB\xA9\x94\xEB\x89\xB4\xEB\xA5\xBC \xEB\x8B\xAB\xEA\xB3\xA0 \xED\x94\x8C\xEB\xA0\x88\xEC\x9D\xB4\xED\x95\x98\xEB\xA9\xB4 \xEC\xB1\x84\xEC\x9B\x8C\xEC\xA0\xB8\xEC\x9A\x94" /* 메뉴를 닫고 플레이하면 채워져요 */);
	}

	// ── 파이프 축 + 양끝 라벨 ─────────────────────────────────────────────
	{
		ImVec2 a, b;
		if (proj({ kPipeStart, 0.0f, 0.0f }, a, sc) && proj({ kPipeEnd, 0.0f, 0.0f }, b, sc))
			dl->AddLine(a, b, sherbet::with_alpha(t.text_dim, 70), 1.0f);
		if (proj({ kPipeStart, 0.35f, 0.0f }, a, sc))
			text_centered(ImVec2(a.x, a.y - line_h), sherbet::with_alpha(t.text, 220), "\xEA\xB2\x8C\xEC\x9E\x84" /* 게임 */);
		if (proj({ kPipeEnd, 0.35f, 0.0f }, b, sc))
			text_centered(ImVec2(b.x, b.y - line_h), sherbet::with_alpha(t.text, 220), "\xEB\xAA\xA8\xEB\x8B\x88\xED\x84\xB0" /* 모니터 */);
	}

	// ── 고리: 켜진 효과(실행 순서). 크기·발광 = GPU ms ───────────────────
	{
		struct ring_item { std::string label; float gpu_ms; float cpu_ms; };
		std::vector<ring_item> items;
		if (!is_loading() && _effects_enabled)
		{
			for (size_t ti : _technique_sorting)
			{
				const technique &tech = _techniques[ti];
				if (!tech.enabled || tech.hidden || tech.effect_index >= _effects.size() || !_effects[tech.effect_index].compiled)
					continue;
				const std::string_view lbl = tech.annotation_as_string("ui_label");
				items.push_back({ std::string(lbl.empty() ? std::string_view(tech.name) : lbl), tech.average_gpu_duration * 1e-6f, tech.average_cpu_duration * 1e-6f });
			}
		}
		const int n = static_cast<int>(items.size());
		if (n == 0)
		{
			if (proj({ 0.0f, 0.6f, 0.0f }, sp, sc))
				text_centered(sp, sherbet::with_alpha(t.text_dim, 200), "\xEC\xBC\x9C\xEC\xA7\x84 \xED\x9A\xA8\xEA\xB3\xBC\xEA\xB0\x80 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94" /* 켜진 효과가 없어요 */);
		}
		else
		{
			std::vector<float> ms(n);
			for (int i = 0; i < n; ++i)
				ms[i] = items[i].gpu_ms;
			std::vector<ring_slot> slots(n);
			layout_rings(ms.data(), n, slots.data());

			// 먼 것부터 그린다(가까운 고리가 위에 오게)
			std::vector<std::pair<float, int>> order(n);
			for (int i = 0; i < n; ++i)
			{
				float d = 0.0f;
				project(cam, { slots[i].x, 0.0f, 0.0f }, vp, sp.x, sp.y, d, sc);
				order[i] = { d, i };
			}
			std::sort(order.begin(), order.end(), [](const std::pair<float, int> &a, const std::pair<float, int> &b) { return a.first > b.first; });

			constexpr int kSeg = 40;
			ImVec2 pts[kSeg];
			for (const std::pair<float, int> &o : order)
			{
				const ring_slot &rs = slots[o.second];
				bool all_ok = true;
				for (int k = 0; k < kSeg && all_ok; ++k)
				{
					const float ang = 6.2831853f * static_cast<float>(k) / static_cast<float>(kSeg);
					all_ok = proj({ rs.x, std::cos(ang) * rs.radius, std::sin(ang) * rs.radius }, pts[k], sc);
				}
				if (!all_ok)
					continue;
				// 글로우 세 겹 — ImGui 는 가산 블렌딩이 없어서 굵고 옅은 선을 겹쳐 흉내 낸다.
				dl->AddPolyline(pts, kSeg, sherbet::with_alpha(t.accent, 25u + static_cast<ImU32>(60.0f * rs.glow)), ImDrawFlags_Closed, 7.0f + 7.0f * rs.glow);
				dl->AddPolyline(pts, kSeg, sherbet::with_alpha(t.accent, 70u + static_cast<ImU32>(90.0f * rs.glow)), ImDrawFlags_Closed, 3.0f);
				dl->AddPolyline(pts, kSeg, sherbet::with_alpha(t.text, 230), ImDrawFlags_Closed, 1.2f);

				// 라벨: 고리 위에 이름, 그 아래 ms. 이름은 UTF-8 경계에서 자른다.
				if (proj({ rs.x, rs.radius + 0.18f, 0.0f }, sp, sc))
				{
					const ring_item &it = items[o.second];
					std::size_t cut = ImMin<std::size_t>(it.label.size(), 22);
					while (cut > 0 && cut < it.label.size() && (static_cast<unsigned char>(it.label[cut]) & 0xC0) == 0x80)
						--cut;
					char lbl[64];
					ImFormatString(lbl, IM_ARRAYSIZE(lbl), "%.*s", static_cast<int>(cut), it.label.c_str());
					text_centered(ImVec2(sp.x, sp.y - line_h * 2.0f), sherbet::with_alpha(t.text, 220), lbl);
					char msb[32];
					if (it.gpu_ms > 0.0f)
						ImFormatString(msb, IM_ARRAYSIZE(msb), "%.2f ms", static_cast<double>(it.gpu_ms));
					else
						ImFormatString(msb, IM_ARRAYSIZE(msb), "%.2f ms CPU", static_cast<double>(it.cpu_ms));
					text_centered(ImVec2(sp.x, sp.y - line_h), sherbet::with_alpha(t.text_dim, 210), msb);
				}
			}
		}
	}

	// ── 게이트: 프레임 상한 ───────────────────────────────────────────────
	{
		static sherbet::frametime::stats gate_stat;
		static bool gate_ok = false;
		static int gate_hz = 0;
		static double gate_t = -1.0;
		if (gate_t < 0.0 || now_d - gate_t >= 0.25)
		{
			gate_t = now_d;
			gate_ok = sherbet::frametime::compute(_sherbet_frames, gate_stat);
			gate_hz = sherbet_monitor_refresh_hz(get_hwnd());
		}
		const sherbet::frametime::diagnosis d = gate_ok
			? sherbet::frametime::diagnose(gate_stat, gate_hz, _sherbet_present_sync_interval)
			: sherbet::frametime::diagnosis {};

		ImU32 col; char word[48];
		switch (d.verdict)
		{
		case sherbet::frametime::cap::vsync:
			col = col_ok;
			ImFormatString(word, IM_ARRAYSIZE(word), "\xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0 %.0f" /* 수직동기 %.0f */, static_cast<double>(d.target_fps));
			break;
		case sherbet::frametime::cap::vsync_divided:
			col = col_warn;
			ImFormatString(word, IM_ARRAYSIZE(word), "\xEC\x88\x98\xEC\xA7\x81\xEB\x8F\x99\xEA\xB8\xB0 1/%d" /* 수직동기 1/%d */, d.divisor);
			break;
		case sherbet::frametime::cap::vsync_other:
		case sherbet::frametime::cap::other:
			col = col_warn;
			ImFormatString(word, IM_ARRAYSIZE(word), "\xEC\xA0\x9C\xED\x95\x9C %.0f" /* 제한 %.0f */, static_cast<double>(d.fps));
			break;
		case sherbet::frametime::cap::none:
			col = col_ok;
			ImFormatString(word, IM_ARRAYSIZE(word), "%s", "\xEC\x97\x86\xEC\x9D\x8C" /* 없음 */);
			break;
		default:
			col = t.text_dim;
			ImFormatString(word, IM_ARRAYSIZE(word), "%s", "\xED\x91\x9C\xEB\xB3\xB8 \xEB\xB6\x80\xEC\xA1\xB1" /* 표본 부족 */);
			break;
		}

		const float g = 0.9f;
		ImVec2 q[4];
		if (proj({ kGateX, g, 0.0f }, q[0], sc) && proj({ kGateX, 0.0f, g }, q[1], sc) && proj({ kGateX, -g, 0.0f }, q[2], sc) && proj({ kGateX, 0.0f, -g }, q[3], sc))
		{
			dl->AddPolyline(q, 4, sherbet::with_alpha(col, 60), ImDrawFlags_Closed, 6.0f);
			dl->AddPolyline(q, 4, sherbet::with_alpha(col, 220), ImDrawFlags_Closed, 1.5f);
		}
		if (proj({ kGateX, g + 0.2f, 0.0f }, sp, sc))
		{
			text_centered(ImVec2(sp.x, sp.y - line_h * 2.0f), sherbet::with_alpha(t.text, 220), "\xEC\x83\x81\xED\x95\x9C" /* 상한 */);
			text_centered(ImVec2(sp.x, sp.y - line_h), sherbet::with_alpha(col, 230), word);
		}
	}

	// ── 입자: 프레임. 간격 = 프레임 시간, 빨강 = 끊김 ─────────────────────
	{
		const particle_stream &ps = _sherbet_engine_particles;
		for (int i = 0; i < ps.count(); ++i)
		{
			const particle &p = ps.at(i);
			const float pr = particle_stream::progress(p, now);
			if (!proj({ particle_stream::x_of(pr), p.lane_y, p.lane_z }, sp, sc))
				continue;
			const float rad = ImClamp(sc * 0.045f, 1.5f, 5.0f);
			if (p.late)
			{
				dl->AddCircleFilled(sp, rad * 3.0f, sherbet::with_alpha(col_bad, 60));
				dl->AddCircleFilled(sp, rad * 1.6f, sherbet::with_alpha(col_bad, 230));
			}
			else
			{
				dl->AddCircleFilled(sp, rad * 2.2f, sherbet::with_alpha(t.accent2, 45));
				dl->AddCircleFilled(sp, rad, sherbet::with_alpha(t.text, 235));
			}
		}
	}

	dl->PopClipRect();

	// ── 범례 ──────────────────────────────────────────────────────────────
	ImGui::TextDisabled("%s", "\xEA\xB3\xA0\xEB\xA6\xAC = \xEC\xBC\x9C\xEC\xA7\x84 \xED\x9A\xA8\xEA\xB3\xBC (\xED\x81\xAC\xEA\xB8\xB0 = GPU ms)   \xC2\xB7   \xEC\x9E\x85\xEC\x9E\x90 = \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 (\xEB\xB9\xA8\xEA\xB0\x95 = \xEB\x81\x8A\xEA\xB9\x80)   \xC2\xB7   \xEA\xB2\x8C\xEC\x9D\xB4\xED\x8A\xB8 = \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\x83\x81\xED\x95\x9C" /* 고리 = 켜진 효과 (크기 = GPU ms) · 입자 = 프레임 (빨강 = 끊김) · 게이트 = 프레임 상한 */);
	ImGui::TextDisabled("%s", "\xEC\x84\xB1\xEC\x9A\xB4 = \xEC\xA7\x80\xEA\xB8\x88 \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\x98 \xEC\x83\x89 (\xED\x9A\x8C\xEC\x83\x89 = \xED\x9A\xA8\xEA\xB3\xBC \xEC\xA0\x84)   \xC2\xB7   \xEB\xB0\x94\xEB\x8B\xA5 = \xEC\xB5\x9C\xEA\xB7\xBC \xEA\xB2\x8C\xEC\x9E\x84 \xEC\xA4\x91 \xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84 \xEC\x8B\x9C\xEA\xB0\x84" /* 성운 = 지금 화면의 색 (회색 = 효과 전) · 바닥 = 최근 게임 중 프레임 시간 */);
	ImGui::TextDisabled("%s", "\xEB\x93\x9C\xEB\x9E\x98\xEA\xB7\xB8 \xED\x9A\x8C\xEC\xA0\x84  \xC2\xB7  \xED\x9C\xA0 \xED\x99\x95\xEB\x8C\x80  \xC2\xB7  \xEB\x8D\x94\xEB\xB8\x94\xED\x81\xB4\xEB\xA6\xAD \xEC\x9B\x90\xEC\x9C\x84\xEC\xB9\x98" /* 드래그 회전 · 휠 확대 · 더블클릭 원위치 */);
}

// SHERBET: 커스텀 사진 배경 잠금 카드 — 「설정」 탭.
//
// 가운데 미리보기는 **가짜 사진**이다(테마색 그라디언트 + 실제와 같은 어두운 스크림).
// 잠긴 사람에게 진짜 이미지 로딩 경로를 태우지 않는다 — 최적화 잠금 카드가 런타임 필드를
// 한 개도 읽지 않는 것과 같은 이유다. 보여주려는 건 사진 자체가 아니라 "창 배경이 사진으로
// 바뀐다" 는 사실이므로, 가짜 그라디언트로도 충분히 전달된다.
void reshade::runtime::sherbet_draw_bg_lock_card(const sherbet::paid::feature &f)
{
	static const char *const kBgLockCaption = ICON_FK_ARROW_UP " \xEC\x98\x88\xEC\x8B\x9C\xEC\x98\x88\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x98\xEB\xA9\xB4 \xEC\x9D\xB4 \xEC\x9E\x90\xEB\xA6\xAC\xEC\x97\x90 \xEB\x82\xB4 \xEC\x82\xAC\xEC\xA7\x84\xEC\x9D\xB4 \xEB\x93\xA4\xEC\x96\xB4\xEC\x99\x80\xEC\x9A\x94"; // "↑ 예시예요 — 구매하면 이 자리에 내 사진이 들어와요"
	static const char *const kBgLockPhoto = "\xEB\x82\xB4 \xEC\x82\xAC\xEC\xA7\x84"; // "내 사진"

	sherbet::begin_card("##bg_lock");
	{
		sherbet_draw_lock_header(f);

		const sherbet::theme &t = sherbet::active_theme();
		ImDrawList *const dl = ImGui::GetWindowDrawList();

		// 미니 오버레이 미리보기. 실제 배경 렌더와 **같은 규칙**으로 그린다:
		// 둥근 모서리 → 사진 → 가독성용 어두운 스크림 → 그 위에 UI.
		const ImVec2 p0 = ImGui::GetCursorScreenPos();
		const float pw = ImMax(120.0f, ImGui::GetContentRegionAvail().x);
		const float ph = ImGui::GetTextLineHeightWithSpacing() * 4.0f + 24.0f;
		const ImVec2 p1(p0.x + pw, p0.y + ph);

		// '사진' 자리 — 테마 액센트에서 액센트2 로 흐르는 대각 그라디언트.
		dl->PushClipRect(p0, p1, true);
		dl->AddRectFilledMultiColor(p0, p1,
			sherbet::with_alpha(t.accent, 210), sherbet::with_alpha(t.accent2, 210),
			sherbet::with_alpha(t.bg1, 230), sherbet::with_alpha(t.accent, 160));
		// 실제 기능이 글씨 가독성을 위해 까는 것과 같은 스크림.
		dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 96));
		dl->PopClipRect();
		dl->AddRect(p0, p1, sherbet::with_alpha(t.border, 200), 12.0f, 0, 1.0f);

		// 스크림 위에 얹히는 가짜 UI — 제목 줄 하나 + 알약 두 개.
		const float pad = 12.0f;
		dl->AddText(ImVec2(p0.x + pad, p0.y + pad), sherbet::with_alpha(t.text, 235), "Sherbet");
		const float chip_y = p0.y + pad + ImGui::GetTextLineHeightWithSpacing() * 1.4f;
		float chip_x = p0.x + pad;
		for (int i = 0; i < 2; ++i)
		{
			const float cw = 52.0f + i * 18.0f, ch = ImGui::GetTextLineHeight() + 6.0f;
			dl->AddRectFilled(ImVec2(chip_x, chip_y), ImVec2(chip_x + cw, chip_y + ch),
				sherbet::with_alpha(i == 0 ? t.accent : t.chip, 220), ch * 0.5f);
			chip_x += cw + 8.0f;
		}
		// 우상단 '내 사진' 배지 — 잘라낸 스크린샷만 봐도 이 영역이 사진 자리임이 보인다.
		{
			const ImVec2 ts = ImGui::CalcTextSize(kBgLockPhoto);
			const ImVec2 b1(p1.x - 10.0f, p0.y + 10.0f + ts.y + 6.0f);
			const ImVec2 b0(b1.x - (ts.x + 16.0f), p0.y + 10.0f);
			dl->AddRectFilled(b0, b1, IM_COL32(0, 0, 0, 150), (b1.y - b0.y) * 0.5f);
			dl->AddText(ImVec2(b0.x + 8.0f, b0.y + 3.0f), sherbet::with_alpha(t.text, 220), kBgLockPhoto);
		}

		ImGui::Dummy(ImVec2(pw, ph));
		ImGui::TextDisabled("%s", kBgLockCaption);
		ImGui::Spacing();

		sherbet_draw_lock_footer(f);
	}
	sherbet::end_card();
}

// SHERBET: 한글 키밀림 방지 진열 카드 — 진짜 표시와 같은 모양의 알약이 영문↔한글로 바뀌는 미니 게임 화면.
// 글자로 "자동으로 바꿔 줘요" 라고만 쓰면 아무것도 안 보여준다. 실제로 뜨는 모습을 보여준다.
void reshade::runtime::sherbet_draw_ime_lock_card(const sherbet::paid::feature &f)
{
	static const char *const kImeLockCaption = ICON_FK_ARROW_UP " \xEC\x98\x88\xEC\x8B\x9C\xEC\x98\x88\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB2\x8C\xEC\x9E\x84 \xED\x99\x94\xEB\xA9\xB4 \xEC\x9C\x84\xEC\xAA\xBD \xEA\xB0\x80\xEC\x9A\xB4\xEB\x8D\xB0\xEC\x97\x90 \xEC\x9D\xB4\xEB\xA0\x87\xEA\xB2\x8C \xEB\x96\xA0\xEC\x9A\x94"; // "↑ 예시예요 — 게임 화면 위쪽 가운데에 이렇게 떠요"
	static const char *const kImeLockFlow = "T \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xED\x95\x9C\xEA\xB8\x80  \xC2\xB7  Enter\xC2\xB7" "Esc \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEC\x98\x81\xEB\xAC\xB8"; // "T 누르면 한글  ·  Enter·Esc 누르면 영문"

	sherbet::begin_card("##ime_lock");
	{
		sherbet_draw_lock_header(f);

		const sherbet::theme &t = sherbet::active_theme();
		ImDrawList *const dl = ImGui::GetWindowDrawList();

		// 미니 게임 화면 — 어두운 띠. 실제 표시와 같은 그리기 규칙(점 + 글자 알약, 한글이면 강조색 테두리).
		const ImVec2 p0 = ImGui::GetCursorScreenPos();
		const float pw = ImMax(120.0f, ImGui::GetContentRegionAvail().x);
		const float ph = ImGui::GetTextLineHeightWithSpacing() * 4.0f + 24.0f;
		const ImVec2 p1(p0.x + pw, p0.y + ph);
		dl->AddRectFilledMultiColor(p0, p1, sherbet::with_alpha(t.bg1, 240), sherbet::with_alpha(t.bg1, 240),
			sherbet::with_alpha(t.bg0, 250), sherbet::with_alpha(t.bg0, 250));
		dl->AddRect(p0, p1, sherbet::with_alpha(t.border, 200), 12.0f, 0, 1.0f);

		// 1.6초마다 영문 ↔ 한글. 바뀐 직후 잠깐 또렷하게 — 실제 표시의 깜빡임과 같은 느낌.
		const double now = ImGui::GetTime();
		const int korean = static_cast<int>(now / 1.6) % 2;
		const float since = static_cast<float>(now - std::floor(now / 1.6) * 1.6);
		const float flash = ImMax(0.0f, 1.0f - since / 1.2f);
		const char *const label = korean ? "\xED\x95\x9C\xEA\xB8\x80" : "\xEC\x98\x81\xEB\xAC\xB8"; // "한글" / "영문"
		const float sz = ImGui::GetFontSize();
		const ImVec2 ts = ImGui::CalcTextSize(label);
		const float r = sz * 0.2f, gap = sz * 0.45f, px = sz * 0.7f, py = sz * 0.3f;
		const float w = px + r * 2.0f + gap + ts.x + px, h = ts.y + py * 2.0f;
		const ImVec2 a(p0.x + (pw - w) * 0.5f, p0.y + 12.0f);
		const float alpha = (korean ? 0.85f : 0.55f) + (korean ? 0.15f : 0.45f) * flash;
		dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), sherbet::with_alpha(t.panel, static_cast<ImU32>(200 * alpha)), h * 0.5f);
		if (korean)
			dl->AddRect(a, ImVec2(a.x + w, a.y + h), sherbet::with_alpha(t.accent, static_cast<ImU32>(170 * alpha)), h * 0.5f, 0, 1.5f);
		dl->AddCircleFilled(ImVec2(a.x + px + r, a.y + h * 0.5f), r,
			sherbet::with_alpha(korean ? t.accent : t.text_dim, static_cast<ImU32>(255 * alpha)));
		dl->AddText(ImVec2(a.x + px + r * 2.0f + gap, a.y + py), sherbet::with_alpha(t.text, static_cast<ImU32>(240 * alpha)), label);

		// 아래쪽 가운데에 동작 한 줄.
		const ImVec2 fs = ImGui::CalcTextSize(kImeLockFlow);
		dl->AddText(ImVec2(p0.x + (pw - fs.x) * 0.5f, p1.y - fs.y - 12.0f), sherbet::with_alpha(t.text_dim, 230), kImeLockFlow);

		ImGui::Dummy(ImVec2(pw, ph));
		ImGui::TextDisabled("%s", kImeLockCaption);
		ImGui::Spacing();

		sherbet_draw_lock_footer(f);
	}
	sherbet::end_card();
}

// ─────────────────────────────────────────────────────────────────────────────
// SHERBET: 사이드공지(sherbet_sidenotice.hpp)
//   단축키 → 작은 창(오버레이를 연 채 큰 메뉴 대신 그린다) → 장소 몇 글자 → Enter 면 채팅으로 바로 올리기,
//   줄을 클릭하면 복사만. 문장은 서버가 역할 있는 것만 내려준다(sherbet::content_sidenotices).
// ─────────────────────────────────────────────────────────────────────────────
static const char *const kSideNone = "\xEC\xB0\xBE\xEB\x8A\x94 \xEC\x9E\xA5\xEC\x86\x8C\xEA\xB0\x80 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94"; // "찾는 장소가 없어요"
static const char *const kSideLoading = "\xEA\xB3\xB5\xEC\xA7\x80 \xEB\xAC\xB8\xEC\x9E\xA5\xEC\x9D\x84 \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEB\x8A\x94 \xEC\xA4\x91\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94 \xE2\x80\x94 \xEC\x9E\xA0\xEC\x8B\x9C \xEB\x92\xA4 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x97\xB4\xEC\x96\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"; // "공지 문장을 불러오는 중이에요 — 잠시 뒤 다시 열어 주세요"
static const char *const kSideCopied = "\xEB\xB3\xB5\xEC\x82\xAC\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\xB1\x84\xED\x8C\x85\xEC\x97\x90\xEC\x84\x9C Ctrl+V"; // "복사했어요 — 채팅에서 Ctrl+V"
static const char *const kSidePosted = "\xEC\x98\xAC\xEB\xA0\xB8\xEC\x96\xB4\xEC\x9A\x94"; // "올렸어요"
static const char *const kSideStopped = "\xEA\xB2\x8C\xEC\x9E\x84 \xEC\xB0\xBD\xEC\x9D\xB4 \xEC\x95\x9E\xEC\x97\x90 \xEC\x97\x86\xEC\x96\xB4\xEC\x84\x9C \xEB\xA9\x88\xEC\xB7\x84\xEC\x96\xB4\xEC\x9A\x94"; // "게임 창이 앞에 없어서 멈췄어요"

static const char *const kSideNoName = "\xEC\x9D\xB4\xEB\xA6\x84(\xEA\xB3\xA0\xEB\xB2\x88)\xEC\x9D\x84 \xEB\xA8\xBC\xEC\xA0\x80 \xEB\xB3\xB5\xEC\x82\xAC\xED\x95\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"; // "이름(고번)을 먼저 복사해 주세요"
static const char *const kSideTowGroup = "\xEC\x8B\xA0\xEC\x84\xB8\xEA\xB3\x84\xEB\xA0\x89\xEC\xB9\xB4"; // "신세계렉카"

// 그룹 이름 → 잠금 기능 id. 모르는 그룹(앞으로 늘어날 것)은 nullptr — 서버가 준 대로 보여준다.
static const char *sherbet_side_feature(const std::string &group)
{
	if (group == "\xEA\xB2\xBD\xEC\xB0\xB0\xEC\xB2\xAD") return "sidenotice_police"; // "경찰청"
	if (group == "\xEB\xB3\xB4\xEC\x95\x88\xEA\xB5\xAD") return "sidenotice_sec";    // "보안국"
	if (group == kSideTowGroup) return "sidenotice_tow";
	return nullptr;
}

// 목록형 그룹(신세계렉카) — 공지 종류를 다 못 외우니 창을 열면 목록이 늘 떠 있고, 줄을 클릭해도 바로 올린다
// (클릭=복사로 두면 클립보드의 이름이 문장으로 덮여 다음 공지에 이름이 안 들어간다).
static bool sherbet_side_listed(const std::string &group)
{
	return group == kSideTowGroup;
}

// 클립보드 글자(UTF-8). 글자가 아니면(그림 등) 빈칸.
static std::string sherbet_side_clipboard()
{
	const char *const s = ImGui::GetClipboardText();
	return s != nullptr ? std::string(s) : std::string();
}

bool reshade::runtime::sherbet_side_any_unlocked() const
{
	return sherbet_feature_unlocked("sidenotice_police") || sherbet_feature_unlocked("sidenotice_sec") || sherbet_feature_unlocked("sidenotice_tow");
}

// ⚠️ sherbet_side_tick() 에서도 부른다 — 그때는 아직 우리 ImGui 컨텍스트가 current 가 아니라서 잠깐 바꿔 끼운다.
void reshade::runtime::sherbet_side_restore_clipboard()
{
	if (!_sherbet_side_restore_on)
		return;
	_sherbet_side_restore_on = false;
	_sherbet_side_restore_at = 0;
	ImGuiContext *const prev = ImGui::GetCurrentContext();
	ImGui::SetCurrentContext(_imgui_context);
	ImGui::SetClipboardText(_sherbet_side_restore.c_str());
	ImGui::SetCurrentContext(prev);
}

// 클립보드에 넣고, send 면 메뉴를 닫은 뒤 채팅 키 → Ctrl+V → Enter 를 시간표대로 보낸다.
// ⚠️ 클립보드를 쓰는 이유: 파엠 채팅은 웹 입력칸이라 Ctrl+V 가 한 번에 정확히 들어간다. 글자를 키로 하나씩
//    치면 한글 입력기를 거쳐 조합이 깨진다(그리고 키밀림 방지가 입력기를 바꾸는 중일 수 있다).
void reshade::runtime::sherbet_side_post(const std::string &text, bool send)
{
	// 렉카 문장이면 클립보드 원문(이름)을 기억해 두고 Enter 뒤에 되돌린다. 복사만 하는 경우는 덮는 게 목적이라 안 한다.
	_sherbet_side_restore_on = send && _sherbet_side_clip_keep_on;
	_sherbet_side_restore_at = 0; // Enter 를 보낸 뒤에 시각을 잡는다(sherbet_side_tick)
	if (_sherbet_side_restore_on)
		_sherbet_side_restore = _sherbet_side_clip_keep;
	_sherbet_side_clip_keep_on = false;
	if (!send)
		_sherbet_side_pend_min = -1; // 복사만 했으면 쿨타임은 안 건드린다
	ImGui::SetClipboardText(text.c_str());
	_sherbet_side_msg_time = std::chrono::high_resolution_clock::now();
	if (send)
	{
		_sherbet_side_poster.start(static_cast<long long>(GetTickCount64()), _sherbet_side_delay_ms);
		_sherbet_side_msg.clear(); // 올리고 나서(send 단계) 채운다
		_sherbet_side_close = true; // 메뉴가 열려 있으면 키가 게임에 안 간다
	}
	else
	{
		_sherbet_side_msg = kSideCopied;
		if (_sherbet_side_quick)
			_sherbet_side_close = true; // 작은 창에서 복사했으면 바로 채팅으로 가게 닫아 준다
	}
}

// 목록에서 하나 골랐다. 문장에 채울 칸({대상}·{시간+30}·{팩션}·[00:00])이 있으면 바로 안 올리고
// 작은 창에서 칸을 차례로 받는다(시간 칸은 지금+N분이 미리 들어 있다). 큰 메뉴 탭에서 골랐어도 작은 창으로.
void reshade::runtime::sherbet_side_choose(const sherbet::sidenotice::entry &e, bool send)
{
	// {클립보드}(렉카) — 미리 복사해 둔 이름을 지금 끼운다. 이름이 없으면 안 올리고 창에 '이름을 먼저 복사' 를 띄운 채 둔다.
	std::string text = e.text;
	_sherbet_side_clip_keep_on = false;
	_sherbet_side_pend_min = -1;
	if (sherbet::sidenotice::has_clip_slot(text))
	{
		// 방금 올린 공지의 되돌리기가 아직 안 끝났으면(클립보드에 문장이 들어 있다) 되돌릴 이름을 그대로 쓴다.
		const std::string raw = _sherbet_side_restore_on ? _sherbet_side_restore : sherbet_side_clipboard();
		std::string name;
		if (!sherbet::sidenotice::clip_name(raw, name))
		{
			_sherbet_side_clip_seq = 0; // '대상' 줄도 다시 읽게
			_sherbet_side_quick = true;
			_sherbet_side_focus = true;
			return;
		}
		text = sherbet::sidenotice::fill_clip(text, name);
		_sherbet_side_clip_keep = raw;
		_sherbet_side_clip_keep_on = true;
		// 쿨타임 — '압류 2분전 (2분)' 이면 이 이름에 2분, 다른 공지면 이 이름 타이머 끝(올라간 순간 반영).
		std::string zone_main, zone_note;
		sherbet::sidenotice::split_note(e.zone, zone_main, zone_note);
		_sherbet_side_pend_target = name;
		_sherbet_side_pend_min = sherbet::sidenotice::note_minutes(zone_note);
	}

	const std::vector<sherbet::sidenotice::slot> slots = sherbet::sidenotice::find_slots(text);
	if (slots.empty())
	{
		sherbet_side_post(text, send);
		return;
	}
	const std::time_t now = std::time(nullptr);
	struct tm lt; localtime_s(&lt, &now);
	_sherbet_side_fill_buf.assign(slots.size(), {});
	for (size_t i = 0; i < slots.size(); ++i)
	{
		const std::string def = sherbet::sidenotice::slot_default(slots[i], lt.tm_hour, lt.tm_min);
		std::snprintf(_sherbet_side_fill_buf[i].data(), _sherbet_side_fill_buf[i].size(), "%s", def.c_str());
	}
	_sherbet_side_fill_text = text;
	_sherbet_side_fill_zone = e.zone;
	_sherbet_side_fill_send = send;
	_sherbet_side_fill_at = 0;
	_sherbet_side_fill_bad = -1;
	_sherbet_side_quick = true;
	_sherbet_side_focus = true;
	// 고번 닉네임 칸이 있으면 입력기를 한글로(닉네임은 대부분 한글이다). 창이 닫히면 원래대로 돌아간다.
	if (_input != nullptr)
		for (const sherbet::sidenotice::slot &s : slots)
			if (s.kind == sherbet::sidenotice::slot_kind::target)
			{
				_input->sherbet_ime_request_korean();
				break;
			}
}

// ⚠️ draw_gui() 앞부분(early-out 위)에서 매 프레임 부른다 — 키를 보낼 때는 메뉴가 닫혀 있어 early-out 상태다.
void reshade::runtime::sherbet_side_tick()
{
	// 렉카 — Enter 를 보내고 조금 뒤에 클립보드를 이름으로 되돌린다. 바로 되돌리면 게임이 렉으로 붙여넣기를
	// 늦게 처리할 때 문장 대신 이름이 붙어 나간다(키는 차례대로 처리되니 그 사이에 붙여넣기가 끝나 있다).
	if (_sherbet_side_restore_on && _sherbet_side_restore_at != 0 && static_cast<long long>(GetTickCount64()) >= _sherbet_side_restore_at)
		sherbet_side_restore_clipboard();
	if (!_sherbet_side_cool.empty()) // 다 되고 3초 지난 쿨타임은 치운다(비면 early-out 이 다시 걸린다)
		_sherbet_side_cool.prune(static_cast<long long>(GetTickCount64()));
	if (!_sherbet_side_poster.active())
		return;
	const sherbet::sidenotice::post_action act = _sherbet_side_poster.tick(static_cast<long long>(GetTickCount64()));
	if (act == sherbet::sidenotice::post_action::none)
		return;

	INPUT in[6] = {};
	const auto key = [&in](int i, WORD vk, bool up) {
		in[i].type = INPUT_KEYBOARD;
		in[i].ki.wVk = vk;
		in[i].ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
		in[i].ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
	};
	// 사이드공지는 일반 채팅창에 친다 — 사이드공지 탭의 '채팅 키'(기본 T).
	const WORD chat = static_cast<WORD>(_sherbet_side_chat_key[0] != 0 ? _sherbet_side_chat_key[0] : 'T');

	// 메뉴를 다시 열었거나 다른 프로그램으로 갔으면 멈춘다 — 키가 엉뚱한 곳(우리 메뉴·카톡)에 들어간다.
	if (_show_overlay || GetForegroundWindow() != static_cast<HWND>(get_hwnd()))
	{
		if (act == sherbet::sidenotice::post_action::release_chat) // 채팅 키를 누른 채 멈추면 게임에 눌린 채로 남는다
		{
			key(0, chat, true);
			SendInput(1, in, sizeof(INPUT));
		}
		_sherbet_side_poster.cancel();
		_sherbet_side_msg = kSideStopped;
		_sherbet_side_msg_time = std::chrono::high_resolution_clock::now();
		sherbet_side_restore_clipboard(); // 렉카 — 멈췄어도 클립보드는 이름으로
		_sherbet_side_pend_min = -1;      // 안 올라갔으니 쿨타임도 안 건드린다
		return;
	}

	switch (act)
	{
	case sherbet::sidenotice::post_action::open_chat:
		key(0, chat, false); // 떼기는 kKeyHoldMs 뒤(release_chat) — 게임이 '눌려 있음' 을 한 프레임은 보게
		SendInput(1, in, sizeof(INPUT));
		break;
	case sherbet::sidenotice::post_action::release_chat:
		key(0, chat, true);
		SendInput(1, in, sizeof(INPUT));
		break;
	case sherbet::sidenotice::post_action::paste:
		// ⚠️ Ctrl+A 로 전체 선택한 뒤 붙여넣는다. 채팅 키(T)를 누르는 순간 키밀림 방지가 한글로 바꿔서
		//    그 T 가 'ㅅ' 으로 채팅칸에 먼저 들어간다(실측: 'ㅅ/경찰청 …' 로 나가 명령어가 깨졌다).
		//    무엇이 먼저 들어가 있든 문장으로 통째로 바꿔치기한다.
		key(0, VK_CONTROL, false);
		key(1, 'A', false);
		key(2, 'A', true);
		key(3, 'V', false);
		key(4, 'V', true);
		key(5, VK_CONTROL, true);
		SendInput(6, in, sizeof(INPUT));
		break;
	case sherbet::sidenotice::post_action::send:
		key(0, VK_RETURN, false);
		key(1, VK_RETURN, true);
		SendInput(2, in, sizeof(INPUT));
		_sherbet_side_msg = kSidePosted;
		_sherbet_side_msg_time = std::chrono::high_resolution_clock::now();
		if (_sherbet_side_restore_on) // 렉카 — 클립보드를 이름으로(위에서 조금 뒤에)
			_sherbet_side_restore_at = static_cast<long long>(GetTickCount64()) + sherbet::sidenotice::kClipRestoreMs;
		if (_sherbet_side_pend_min >= 0) // 렉카 쿨타임 — 실제로 올라간 지금부터
		{
			_sherbet_side_cool.posted(_sherbet_side_pend_target, _sherbet_side_pend_min, static_cast<long long>(GetTickCount64()));
			_sherbet_side_pend_min = -1;
		}
		break;
	default:
		break;
	}
}

// SHERBET: 휴대폰 커서(sherbet_phone.hpp) — K 로 휴대폰을 열면 왼쪽 Alt 를 대신 눌러 커서를 켠다.
// 게임이 커서를 감추는 길은 둘이다: ShowCursor(FALSE)(플래그가 꺼진다) 와 SetCursor(nullptr)(핸들이 빈다).
static bool sherbet_cursor_visible()
{
	CURSORINFO ci = {};
	ci.cbSize = sizeof(ci);
	return GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) != 0 && ci.hCursor != nullptr;
}

// ⚠️ draw_gui() 앞부분(early-out 위)에서 매 프레임 부른다 — Alt 를 보내는 순간은 메뉴가 닫힌 게임 중이다.
void reshade::runtime::sherbet_phone_tick()
{
	_input->sherbet_phone_config(_sherbet_phone_on);
	// 꺼져 있으면 아무것도 안 읽는다. 단, 누르고 있는 Alt 가 있으면 떼고 나서 끝낸다.
	if (!_sherbet_phone_on && _sherbet_phone.release_at == 0)
	{
		_sherbet_phone = sherbet::phone::state();
		return;
	}

	const long long now = static_cast<long long>(GetTickCount64());
	// 우리 메뉴가 받고 있는 키는 게임에 안 간다 — 세지 않는다.
	const bool ours = _show_overlay || _input->is_blocking_keyboard_input();

	// 채팅을 마우스로 닫았으면 Enter·Esc 가 안 온다 — 이동 키를 길게 누르면 채팅이 끝난 것으로 본다.
	const bool move[sherbet::ime::kMoveKeys] = {
		!ours && _input->is_key_down('W'), !ours && _input->is_key_down('A'), !ours && _input->is_key_down('S'), !ours && _input->is_key_down('D') };
	if (sherbet::phone::chat_ended_by_moving(_sherbet_phone, now, _input->sherbet_phone_chat_open(), move))
		_input->sherbet_phone_chat_close();

	sherbet::phone::frame f;
	f.enabled = _sherbet_phone_on;
	// FPS 가 낮으면 한 프레임 사이에 눌렀다 뗀 키가 '눌림' 으로 안 보인다 — 그것도 누른 것으로 센다.
	f.key_pressed = !ours && (_input->is_key_pressed(sherbet::phone::kPhoneKey) || _input->sherbet_is_key_tapped(sherbet::phone::kPhoneKey));
	f.typing = _input->sherbet_phone_chat_open() || _input->sherbet_ime_whisper_active();
	f.cursor_visible = sherbet_cursor_visible();
	f.can_send = !_show_overlay && GetForegroundWindow() == static_cast<HWND>(get_hwnd());
	f.modifier_down = _input->is_key_down(VK_SHIFT) || _input->is_key_down(VK_CONTROL) || _input->is_key_down(VK_MENU);

	const bool was_waiting = _sherbet_phone.fire_at != 0;
	const sherbet::phone::action act = sherbet::phone::tick(_sherbet_phone, now, f);

	// 기록 — 구매자 PC 에서 안 될 때 ReShade.log 만 받아 보면 어디서 걸렸는지 알 수 있게 남긴다.
	// 커서 상태를 읽을 수 있는지(휴대폰 커서가 윈도우 커서로 뜨는지)도 이 기록으로 확인한다. 줄 수는 한 번 켠 게임에서 300줄까지.
	const auto note = [this](const char *what, const sherbet::phone::frame &at) {
		if (_sherbet_phone_log_left <= 0)
			return;
		--_sherbet_phone_log_left;
		log::message(log::level::info, "Sherbet phone cursor: %s (typing=%d cursor=%d can_send=%d modifier=%d)",
			what, at.typing ? 1 : 0, at.cursor_visible ? 1 : 0, at.can_send ? 1 : 0, at.modifier_down ? 1 : 0);
	};
	// 커서 줄은 게임이 앞에 있고 메뉴가 닫혔을 때만(바탕화면에서 바뀌는 것은 볼 일이 없다), 그리고 200줄까지만 쓴다 —
	// 커서가 깜빡거려 줄 수를 다 써 버리면 정작 K 기록이 안 남는다.
	if (const int seen = f.cursor_visible ? 1 : 0; f.can_send && seen != _sherbet_phone_cursor_seen)
	{
		_sherbet_phone_cursor_seen = seen;
		if (_sherbet_phone_log_left > 100)
			note(seen ? "cursor shown" : "cursor hidden", f);
	}
	if (f.key_pressed)
		note(_sherbet_phone.fire_at != 0 && !was_waiting ? "K pressed, waiting" : "K pressed, ignored", f);
	if (was_waiting && _sherbet_phone.fire_at == 0 && act == sherbet::phone::action::none)
		note("gave up", f);
	if (_sherbet_phone_check_at != 0 && now >= _sherbet_phone_check_at)
	{
		_sherbet_phone_check_at = 0;
		note("result after Alt", f);
	}

	if (act == sherbet::phone::action::none)
		return;
	if (act == sherbet::phone::action::press)
	{
		note("Alt sent", f);
		_sherbet_phone_check_at = now + 500;
	}

	INPUT in = {};
	in.type = INPUT_KEYBOARD;
	in.ki.wVk = static_cast<WORD>(sherbet::phone::kCursorKey);
	in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(sherbet::phone::kCursorKey, MAPVK_VK_TO_VSC));
	in.ki.dwFlags = act == sherbet::phone::action::release ? KEYEVENTF_KEYUP : 0;
	SendInput(1, &in, sizeof(INPUT));
}

// 렉카 쿨타임 한 줄 — 이름(그림 문자 뺀 것)과 오른쪽 글자('1:42' / '2분 지났어요').
struct sherbet_side_cool_row
{
	std::string name, right;
	bool done = false;
};
static std::vector<sherbet_side_cool_row> sherbet_side_cool_rows(const sherbet::sidenotice::cooldowns &cool, long long now_ms)
{
	std::vector<sherbet_side_cool_row> rows;
	for (const sherbet::sidenotice::cooldown &c : cool.items())
	{
		sherbet_side_cool_row r;
		r.name = sherbet::sidenotice::display_text(c.target);
		r.right = sherbet::sidenotice::format_remaining(c.end_ms - now_ms);
		r.done = r.right.empty();
		if (r.done)
			r.right = std::to_string(c.minutes) + "\xEB\xB6\x84 \xEC\xA7\x80\xEB\x82\xAC\xEC\x96\xB4\xEC\x9A\x94"; // "N분 지났어요"
		rows.push_back(std::move(r));
	}
	return rows;
}

// 렉카 쿨타임 HUD — 게임 중(메뉴 닫힘) 작은 창 자리(가운데 x, 위쪽 y)에 줄마다 '⏱ 하은(210)   1:42'.
// 다 된 줄은 'N분 지났어요' 가 강조색으로 깜빡이다가 3초 뒤 사라진다. 입력은 안 받는다(그리기만) —
// ✕ 로 지우기는 창을 열었을 때 창 맨 위 타이머 줄에서.
// ⚠️ draw_gui() early-out 아래에서 불린다 — 타이머가 있으면 early-out 면제 조건(_sherbet_side_cool)이 막아 준다.
void reshade::runtime::sherbet_draw_side_cool_hud()
{
	const sherbet::theme &t = sherbet::active_theme();
	const ImGuiViewport *const vp = ImGui::GetMainViewport();
	ImFont *const font = ImGui::GetFont();
	const float sz = _imgui_context->Style.FontSizeBase * 1.05f; // 상수 배율 — 동적 아틀라스 재굽기 방지
	const long long now = static_cast<long long>(GetTickCount64());
	const float pulse = 0.6f + 0.4f * sinf(static_cast<float>(now % 1000000) * 0.006f);

	const std::vector<sherbet_side_cool_row> rows = sherbet_side_cool_rows(_sherbet_side_cool, now);
	if (rows.empty())
		return;
	float name_w = 0.0f, right_w = 0.0f;
	bool any_done = false;
	for (const sherbet_side_cool_row &r : rows)
	{
		name_w = ImMax(name_w, font->CalcTextSizeA(sz, FLT_MAX, 0.0f, r.name.c_str()).x);
		// 숫자 폭이 초마다 달라 상자가 출렁이지 않게 '0:00' 폭을 바닥으로 잡는다.
		right_w = ImMax(right_w, ImMax(font->CalcTextSizeA(sz, FLT_MAX, 0.0f, r.right.c_str()).x, font->CalcTextSizeA(sz, FLT_MAX, 0.0f, "0:00").x));
		any_done = any_done || r.done;
	}
	const float icon_w = font->CalcTextSizeA(sz, FLT_MAX, 0.0f, ICON_FK_CLOCK).x;
	const float pad_x = sz * 0.7f, pad_y = sz * 0.35f, gap = sz * 0.45f, line_h = sz * 1.4f;
	const float w = pad_x + icon_w + gap + name_w + gap * 2.0f + right_w + pad_x;
	const float h = pad_y * 2.0f + line_h * static_cast<float>(rows.size());
	const float x = ImClamp(vp->Pos.x + vp->Size.x * _sherbet_side_pos[0] - w * 0.5f, vp->Pos.x, ImMax(vp->Pos.x, vp->Pos.x + vp->Size.x - w));
	const float y = ImClamp(vp->Pos.y + vp->Size.y * _sherbet_side_pos[1], vp->Pos.y, ImMax(vp->Pos.y, vp->Pos.y + vp->Size.y - h));

	ImDrawList *const dl = ImGui::GetForegroundDrawList();
	dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), sherbet::with_alpha(t.panel, 215), sz * 0.45f);
	dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h),
		sherbet::with_alpha(t.accent, any_done ? static_cast<int>(255 * pulse) : 110), sz * 0.45f, 0, 1.5f);
	for (size_t i = 0; i < rows.size(); ++i)
	{
		const sherbet_side_cool_row &r = rows[i];
		const float ly = y + pad_y + line_h * static_cast<float>(i) + (line_h - sz) * 0.5f;
		const ImU32 accent = sherbet::with_alpha(t.accent, r.done ? static_cast<int>(255 * pulse) : 255);
		dl->AddText(font, sz, ImVec2(x + pad_x, ly), r.done ? accent : sherbet::with_alpha(t.text_dim, 230), ICON_FK_CLOCK);
		dl->AddText(font, sz, ImVec2(x + pad_x + icon_w + gap, ly), sherbet::with_alpha(t.text, 240), r.name.c_str());
		const float rw = font->CalcTextSizeA(sz, FLT_MAX, 0.0f, r.right.c_str()).x;
		dl->AddText(font, sz, ImVec2(x + w - pad_x - rw, ly), accent, r.right.c_str());
	}
}

void reshade::runtime::sherbet_draw_side_quick()
{
	const sherbet::theme &t = sherbet::active_theme();
	const ImGuiViewport *const vp = ImGui::GetMainViewport();
	const float fs = _imgui_context->Style.FontSizeBase * _imgui_context->Style.FontScaleMain;
	// 작은 박스 하나(구매자 의견: '너무 크다'). 검색은 좁게, 칸 채우기는 미리보기 문장이 들어가게 조금 넓게.
	const float w = ImMin(vp->Size.x - 32.0f, fs * (_sherbet_side_fill_text.empty() ? 21.0f : 27.0f));

	// 권한 있는 그룹 문장만. (서버도 역할로 거르지만 '잠금 화면 미리보기' 를 켜면 여기서도 잠근다.)
	std::vector<sherbet::sidenotice::entry> list;
	for (const sherbet::sidenotice::entry &e : sherbet::content_sidenotices())
		if (const char *const f = sherbet_side_feature(e.group); f == nullptr || sherbet_feature_unlocked(f))
			list.push_back(e);
	bool many_groups = false;
	for (const sherbet::sidenotice::entry &e : list)
		if (e.group != list.front().group) { many_groups = true; break; }
	bool has_listed = false, has_other = false; // 목록형(렉카) 문장이 있나 / 검색형(경찰청·보안국)이 있나
	for (const sherbet::sidenotice::entry &e : list)
		(sherbet_side_listed(e.group) ? has_listed : has_other) = true;

	// 위치 — 끌어서 옮길 수 있다(FPS 표시와 같은 규칙: **끄는 동안만** 위치를 따라가 저장하고, 평소엔 저장값에 놓는다).
	// 저장값은 화면 비율(가운데 x, 위쪽 y)이라 해상도가 바뀌어도 같은 자리다.
	ImGuiWindow *const quick_window = ImGui::FindWindowByName("##sherbet_side_quick");
	const bool quick_dragging = quick_window != nullptr && _imgui_context->MovingWindow == quick_window;
	if (!quick_dragging)
		ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * _sherbet_side_pos[0], vp->Pos.y + vp->Size.y * _sherbet_side_pos[1]), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
	ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0.0f), ImVec2(w, vp->Size.y * 0.7f));
	if (_sherbet_side_focus)
		ImGui::SetNextWindowFocus();
	ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(sherbet::with_alpha(t.bg0, 246)));
	ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(sherbet::with_alpha(t.accent, 150)));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(fs * 0.55f, fs * 0.5f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
	ImGui::Begin("##sherbet_side_quick", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
		ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar);
	ImGui::PopStyleVar(2);
	ImGui::PopStyleColor(2);
	if (quick_dragging)
	{
		const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
		_sherbet_side_pos[0] = ImClamp((wp.x + ws.x * 0.5f - vp->Pos.x) / ImMax(1.0f, vp->Size.x), 0.0f, 1.0f);
		_sherbet_side_pos[1] = ImClamp((wp.y - vp->Pos.y) / ImMax(1.0f, vp->Size.y), 0.0f, 0.95f);
		_sherbet_side_pos_dirty = true;
	}
	else if (_sherbet_side_pos_dirty)
	{
		_sherbet_side_pos_dirty = false;
		save_config(); // 놓았다 — 한 번만 저장
	}

	// ── 칸 채우기 단계(수배·알디컨·영장·보습) ──────────────────────────────────
	// 문장에 채울 칸이 있는 항목을 고르면 여기로 온다. 칸이 차례로 있고 Enter 면 다음 칸, 마지막 칸에서
	// Enter 면 올라간다. 시간 칸은 지금+N분이 골라진 채로 떠서 그대로 Enter 하거나 '2135' 처럼 덮어 친다.
	// 고번 닉네임은 '141정렬' '141 정렬' '141/정렬' 어느 쪽이든 '141/정렬' 로. Esc 는 목록으로.
	if (!_sherbet_side_fill_text.empty())
	{
		namespace sn = sherbet::sidenotice;
		const std::vector<sn::slot> slots = sn::find_slots(_sherbet_side_fill_text);
		if (_sherbet_side_fill_buf.size() != slots.size())
			_sherbet_side_fill_buf.resize(slots.size());
		const int n = static_cast<int>(slots.size());
		_sherbet_side_fill_at = ImClamp(_sherbet_side_fill_at, 0, ImMax(0, n - 1));

		ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.accent), "%s", ICON_FK_COMMENTS);
		ImGui::SameLine();
		ImGui::TextUnformatted(_sherbet_side_fill_zone.c_str());

		const auto label_of = [](const sn::slot &s) -> std::string {
			if (s.kind == sn::slot_kind::target) return "\xEA\xB3\xA0\xEB\xB2\x88 \xEB\x8B\x89\xEB\x84\xA4\xEC\x9E\x84"; // "고번 닉네임"
			return s.label;
		};
		float label_w = 0.0f;
		for (const sn::slot &s : slots)
			label_w = ImMax(label_w, ImGui::CalcTextSize(label_of(s).c_str()).x);

		std::vector<std::string> values(slots.size());
		std::vector<bool> ok(slots.size(), false);
		int enter_at = -1;
		for (int i = 0; i < n; ++i)
		{
			const sn::slot &s = slots[static_cast<size_t>(i)];
			ImGui::PushID(i);
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(label_of(s).c_str());
			ImGui::SameLine(label_w + _imgui_context->Style.WindowPadding.x + fs * 0.8f);
			if (_sherbet_side_focus && i == _sherbet_side_fill_at)
			{
				ImGui::SetKeyboardFocusHere();
				_sherbet_side_focus = false;
			}
			ImGui::SetNextItemWidth(s.kind == sn::slot_kind::time ? fs * 5.0f : -FLT_MIN);
			// 조합 중인 칸은 안내 문구를 숨긴다(첫 글자 조합 동안 '141 정렬' 이 글자 밑에 겹쳐 보인다).
			const bool composing_here = i == _sherbet_side_fill_at && _input != nullptr && !_input->text_composition().empty();
			const char *const hint = s.kind == sn::slot_kind::target && !composing_here ? "141 \xEC\xA0\x95\xEB\xA0\xAC" : ""; // "141 정렬"
			if (ImGui::InputTextWithHint("##fill", hint, _sherbet_side_fill_buf[static_cast<size_t>(i)].data(), _sherbet_side_fill_buf[static_cast<size_t>(i)].size(),
					ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll))
				enter_at = i;
			if (ImGui::IsItemActive())
				_sherbet_side_fill_at = i; // 마우스로 다른 칸을 눌렀으면 거기서부터
			ok[static_cast<size_t>(i)] = sn::slot_value(s, _sherbet_side_fill_buf[static_cast<size_t>(i)].data(), values[static_cast<size_t>(i)]);
			if (!ok[static_cast<size_t>(i)])
				values[static_cast<size_t>(i)].clear();
			ImGui::PopID();
		}

		// 미리보기 — 아직 안 채운 칸은 '…' 로
		const std::string filled = sn::fill_slots(_sherbet_side_fill_text, slots, values, "\xE2\x80\xA6");
		ImGui::Spacing();
		ImGui::TextDisabled("%s", "\xEC\x98\xAC\xEB\x9D\xBC\xEA\xB0\x88 \xEB\xAC\xB8\xEC\x9E\xA5"); // "올라갈 문장"
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextUnformatted(filled.c_str());
		ImGui::PopTextWrapPos();
		// 닉네임이 아주 길면 채팅칸 상한(166자)을 넘어 끝이 잘린다 — 올리기 전에 알려 준다(막지는 않는다).
		if (const size_t chars = sn::char_count(filled); chars > sn::kChatMaxChars)
			ImGui::TextColored(ImVec4(1.0f, 0.70f, 0.35f, 1.0f),
				"\xEC\xB1\x84\xED\x8C\x85 \xEA\xB8\x80\xEC\x9E\x90 \xEC\x88\x98\xEB\xA5\xBC \xEB\x84\x98\xEC\x96\xB4\xEC\x9A\x94 (%d/%d) \xE2\x80\x94 \xEB\x81\x9D\xEC\x9D\xB4 \xEC\x9E\x98\xEB\xA6\xB4 \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94", // "채팅 글자 수를 넘어요 (%d/%d) — 끝이 잘릴 수 있어요"
				static_cast<int>(chars), static_cast<int>(sn::kChatMaxChars));

		if (_sherbet_side_fill_bad >= 0 && _sherbet_side_fill_bad < n && !ok[static_cast<size_t>(_sherbet_side_fill_bad)])
		{
			const sn::slot &bad = slots[static_cast<size_t>(_sherbet_side_fill_bad)];
			const char *const why =
				bad.kind == sn::slot_kind::target ? "\xEA\xB3\xA0\xEB\xB2\x88\xEA\xB3\xBC \xEB\x8B\x89\xEB\x84\xA4\xEC\x9E\x84\xEC\x9D\x84 141 \xEC\xA0\x95\xEB\xA0\xAC \xEC\xB2\x98\xEB\x9F\xBC \xEC\x8D\xA8 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94" : // "고번과 닉네임을 141 정렬 처럼 써 주세요"
				bad.kind == sn::slot_kind::time ? "\xEC\x8B\x9C\xEA\xB0\x84\xEC\x9D\x84 21:35 \xEB\x82\x98 2135 \xEC\xB2\x98\xEB\x9F\xBC \xEC\x8D\xA8 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94" : // "시간을 21:35 나 2135 처럼 써 주세요"
				"\xEB\xB9\x84\xEC\x96\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94"; // "비어 있어요"
			ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", why);
		}

		if (enter_at >= 0)
		{
			if (!ok[static_cast<size_t>(enter_at)])
			{
				_sherbet_side_fill_bad = enter_at;
				_sherbet_side_fill_at = enter_at;
				_sherbet_side_focus = true; // Enter 로 빠진 칸에 다시 커서
			}
			else if (enter_at < n - 1)
			{
				_sherbet_side_fill_bad = -1;
				_sherbet_side_fill_at = enter_at + 1; // 다음 칸
				_sherbet_side_focus = true;
			}
			else
			{
				// 마지막 칸 — 다 맞으면 올리고, 아니면 처음 틀린 칸으로 돌아간다.
				int first_bad = -1;
				for (int i = 0; i < n && first_bad < 0; ++i)
					if (!ok[static_cast<size_t>(i)])
						first_bad = i;
				if (first_bad < 0)
				{
					const bool send = _sherbet_side_fill_send;
					_sherbet_side_fill_text.clear();
					sherbet_side_post(filled, send);
				}
				else
				{
					_sherbet_side_fill_bad = first_bad;
					_sherbet_side_fill_at = first_bad;
					_sherbet_side_focus = true;
				}
			}
		}
		else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
		{
			_sherbet_side_fill_text.clear();
			_sherbet_side_focus = true; // 검색칸으로
		}

		ImGui::Spacing();
		ImGui::TextDisabled("%s", _sherbet_side_fill_at < n - 1
			? "Enter \xEB\x8B\xA4\xEC\x9D\x8C \xEC\xB9\xB8  \xC2\xB7  Esc \xEB\x92\xA4\xEB\xA1\x9C" // "Enter 다음 칸  ·  Esc 뒤로"
			: _sherbet_side_fill_send
				? "Enter \xEC\x98\xAC\xEB\xA6\xAC\xEA\xB8\xB0  \xC2\xB7  Esc \xEB\x92\xA4\xEB\xA1\x9C"  // "Enter 올리기  ·  Esc 뒤로"
				: "Enter \xEB\xB3\xB5\xEC\x82\xAC  \xC2\xB7  Esc \xEB\x92\xA4\xEB\xA1\x9C"); // "Enter 복사  ·  Esc 뒤로"
		ImGui::End();
		return;
	}

	// 렉카 쿨타임 — 게임 중 HUD 와 같은 줄을 창 맨 위에(같은 자리라 창을 열어도 타이머가 제자리다).
	// 줄 오른쪽 ✕ = 그 타이머 지우기. 게임 중 HUD 는 누를 수 없다(클릭이 게임으로 가고 FiveM 이 커서를
	// 가운데 고정한다) — 지우는 건 창을 열었을 때 여기서.
	{
		const std::vector<sherbet_side_cool_row> rows = sherbet_side_cool_rows(_sherbet_side_cool, static_cast<long long>(GetTickCount64()));
		const float x_sz = ImGui::GetTextLineHeight();
		int drop = -1;
		for (size_t i = 0; i < rows.size(); ++i)
		{
			const sherbet_side_cool_row &r = rows[i];
			ImGui::PushID(static_cast<int>(i));
			const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
			ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(r.done ? t.accent : t.text_dim), "%s", ICON_FK_CLOCK);
			ImGui::SameLine();
			ImGui::TextUnformatted(r.name.c_str());
			ImGui::SameLine(right - x_sz - fs * 0.6f - ImGui::CalcTextSize(r.right.c_str()).x);
			ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.accent), "%s", r.right.c_str());
			ImGui::SameLine(right - x_sz);
			if (ImGui::InvisibleButton("##cool_x", ImVec2(x_sz, x_sz)))
				drop = static_cast<int>(i);
			// ✕ 는 글꼴에 없어서 선 두 개로 그린다.
			const bool x_hot = ImGui::IsItemHovered();
			const ImVec2 c = ImVec2((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
			const float k = x_sz * 0.22f;
			const ImU32 x_col = x_hot ? t.text : sherbet::with_alpha(t.text_dim, 200);
			ImGui::GetWindowDrawList()->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), x_col, 1.6f);
			ImGui::GetWindowDrawList()->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), x_col, 1.6f);
			if (x_hot)
				ImGui::SetTooltip("%s", "\xED\x83\x80\xEC\x9D\xB4\xEB\xA8\xB8 \xEC\xA7\x80\xEC\x9A\xB0\xEA\xB8\xB0"); // "타이머 지우기"
			ImGui::PopID();
		}
		if (drop >= 0)
		{
			_sherbet_side_cool.dismiss(_sherbet_side_cool.items()[static_cast<size_t>(drop)].target);
			_sherbet_side_focus = true; // 입력칸으로 커서 되돌리기
		}
		if (!rows.empty())
			ImGui::Separator();
	}

	// 입력칸 — 친 그대로 둔다. 영문 상태로 한글을 친 경우(키밀림 방지 때문에 게임 중엔 영문이다)엔
	// 두벌식으로 읽은 모양('qls1' → '빈1')을 칸 오른쪽에 흐리게 보여 준다. 검색은 두 가지 다 본다.
	const auto input_cb = [](ImGuiInputTextCallbackData *d) -> int {
		runtime *const self = static_cast<runtime *>(d->UserData);
		if (d->EventFlag == ImGuiInputTextFlags_CallbackCharFilter)
		{
			// 단축키(스페이스바 + `)로 열면 그 ` 와 꾹 누른 스페이스바 반복이 입력칸에 찍힌다. 장소 이름엔
			// ` 가 없고 맨 앞 공백도 쓸모없으니 버린다.
			if (d->EventChar == '`' || (d->EventChar == ' ' && self->_sherbet_side_query[0] == '\0'))
				return 1;
		}
		else if (d->EventFlag == ImGuiInputTextFlags_CallbackHistory)
		{
			if (d->EventKey == ImGuiKey_UpArrow) --self->_sherbet_side_sel;
			else if (d->EventKey == ImGuiKey_DownArrow) ++self->_sherbet_side_sel;
		}
		else if (d->EventFlag == ImGuiInputTextFlags_CallbackEdit)
		{
			// 친 글자는 그대로 둔다(영어 'atm' 도 쳐야 한다). 한글 자판으로 읽은 모양은 칸 오른쪽에 따로 보여 준다.
			self->_sherbet_side_sel = 0; // 검색어가 바뀌면 맨 위부터
		}
		return 0;
	};
	// 렉카만 있으면(목록형 그룹만) 검색칸이 없다 — 열면 목록뿐, ↑↓ 로 고르고 Enter 또는 클릭.
	// 단축키를 L 같은 글자 키로 잡으면 그 글자가 검색칸에 찍혀 목록이 검색 결과로 바뀌었다(정렬 실측).
	const bool no_search = has_listed && !has_other;
	const int sel_before = _sherbet_side_sel;
	bool enter = false;
	if (no_search)
	{
		_sherbet_side_query[0] = '\0';
		_sherbet_side_focus = false;
		if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) --_sherbet_side_sel;
		if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) ++_sherbet_side_sel;
		enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
	}
	else
	{
		if (_sherbet_side_focus)
		{
			ImGui::SetKeyboardFocusHere();
			_sherbet_side_focus = false;
		}
		ImGui::SetNextItemWidth(-FLT_MIN);
		// 첫 글자를 조합하는 동안엔 칸이 아직 비어 있어 안내 문구가 조합 글자 밑에 겹쳐 보인다 — 그동안은 숨긴다.
		const bool composing = _input != nullptr && !_input->text_composition().empty();
		const char *const query_hint = "\xEC\x82\xAC\xEC\x9D\xB4\xEB\x93\x9C\xEA\xB3\xB5\xEC\xA7\x80 \xC2\xB7 \xEC\x9E\xA5\xEC\x86\x8C \xEC\x9E\x85\xEB\xA0\xA5"; // "사이드공지 · 장소 입력"
		enter = ImGui::InputTextWithHint("##side_q", composing ? "" : query_hint, _sherbet_side_query, sizeof(_sherbet_side_query),
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackEdit | ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackCharFilter, input_cb, this);
		// 영문 키가 섞여 있으면 한글 자판으로 읽은 모양을 칸 안 오른쪽에 — "→ 빈1"
		const std::string composed = sherbet::sidenotice::compose_utf8(_sherbet_side_query);
		if (composed != _sherbet_side_query)
		{
			const std::string hint = std::string(ICON_FK_LONG_ARROW_RIGHT " ") + composed; // 유니코드 → 는 폰트에 없을 수 있어 아이콘 글꼴로
			const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
			const ImVec2 ts = ImGui::CalcTextSize(hint.c_str());
			const float pad = _imgui_context->Style.FramePadding.x;
			ImGui::GetWindowDrawList()->AddText(ImVec2(b.x - pad - ts.x, a.y + (b.y - a.y - ts.y) * 0.5f),
				sherbet::with_alpha(t.text_dim, 200), hint.c_str());
		}
	}

	// 검색어 = 입력칸 + 한글 입력기가 지금 조합 중인 글자(치는 즉시 결과가 바뀌게). 검색칸이 없으면 늘 빈칸 = 목록.
	std::string query = _sherbet_side_query;
	if (!no_search && _input != nullptr && !_input->text_composition().empty())
	{
		const std::wstring &wc = _input->text_composition();
		std::string comp(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, wc.c_str(), static_cast<int>(wc.size()), nullptr, 0, nullptr, nullptr)), '\0');
		WideCharToMultiByte(CP_UTF8, 0, wc.c_str(), static_cast<int>(wc.size()), comp.data(), static_cast<int>(comp.size()), nullptr, nullptr);
		query += comp;
	}
	// 렉카(목록형) — 빈 검색어면 그 그룹 공지를 늘 다 보여 준다(다 못 외운다). 순서는 서버가 준 대로(정렬이 정한 순서).
	const bool list_mode = has_listed && query.empty();
	std::vector<size_t> hits = sherbet::sidenotice::search(list, query);
	if (list_mode)
		hits.erase(std::remove_if(hits.begin(), hits.end(), [&list](size_t k) { return !sherbet_side_listed(list[k].group); }), hits.end());
	if (hits.empty())
		_sherbet_side_sel = 0;
	else
		_sherbet_side_sel = ImClamp(_sherbet_side_sel, 0, static_cast<int>(hits.size()) - 1);
	const bool sel_moved = _sherbet_side_sel != sel_before;

	// 렉카 — 지금 클립보드의 이름('대상' 줄). 클립보드가 바뀌었을 때만 다시 읽는다(매 프레임 열면 다른
	// 프로그램의 복사를 막을 수 있다). 방금 올린 공지의 되돌리기가 남아 있으면 그 이름이 곧 돌아올 이름이다.
	std::string clip_shown;
	if (has_listed)
	{
		const unsigned long seq = GetClipboardSequenceNumber();
		if (seq != _sherbet_side_clip_seq || seq == 0)
		{
			std::string name;
			const char *const raw = ImGui::GetClipboardText();
			_sherbet_side_clip_name = raw != nullptr && sherbet::sidenotice::clip_name(raw, name) ? name : std::string();
			if (raw != nullptr) // 못 열었으면(다른 프로그램이 잡고 있음) 다음 프레임에 다시
				_sherbet_side_clip_seq = seq;
		}
		clip_shown = _sherbet_side_clip_name;
		if (std::string name; _sherbet_side_restore_on && sherbet::sidenotice::clip_name(_sherbet_side_restore, name))
			clip_shown = name;
		if (!clip_shown.empty())
		{
			ImGui::TextDisabled("%s", "\xEB\x8C\x80\xEC\x83\x81"); // "대상"
			ImGui::SameLine();
			ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.accent), "%s", sherbet::sidenotice::display_text(clip_shown).c_str());
		}
		else
		{
			ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "%s", kSideNoName);
		}
	}
	if (enter && !hits.empty())
		sherbet_side_choose(list[hits[static_cast<size_t>(_sherbet_side_sel)]], true);
	if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
		_sherbet_side_close = true;

	// 결과 — 칠 때만, 한 줄짜리 최대 5줄(장소 이름만). 빈 검색어면 입력칸 하나만 보인다(작은 박스).
	// 렉카는 빈 검색어여도 목록 전부(최대 12줄, 클릭하기 좋게 줄을 조금 높게).
	if (list.empty())
	{
		ImGui::TextDisabled("%s", kSideLoading);
	}
	else if (!query.empty() && hits.empty())
	{
		ImGui::TextDisabled("%s", kSideNone);
	}
	else if (!query.empty() || list_mode)
	{
		const float line = ImGui::GetTextLineHeight();
		const float row_h = line + fs * (list_mode ? 0.55f : 0.3f);
		const int shown = ImMin(static_cast<int>(hits.size()), list_mode ? 12 : 5);
		ImGui::BeginChild("##side_rows", ImVec2(0.0f, shown * (row_h + _imgui_context->Style.ItemSpacing.y)), ImGuiChildFlags_None);
		ImDrawList *const dl = ImGui::GetWindowDrawList();
		bool all_listed = true;
		for (int i = 0; i < static_cast<int>(hits.size()); ++i)
		{
			const sherbet::sidenotice::entry &e = list[hits[static_cast<size_t>(i)]];
			const bool listed = sherbet_side_listed(e.group);
			all_listed = all_listed && listed;
			ImGui::PushID(static_cast<int>(hits[static_cast<size_t>(i)]));
			if (ImGui::Selectable("##row", i == _sherbet_side_sel, ImGuiSelectableFlags_None, ImVec2(0.0f, row_h)))
				sherbet_side_choose(e, listed); // 클릭 = 복사만(렉카는 바로 올리기)
			if (ImGui::IsItemHovered() && ImGui::BeginTooltip())
			{
				// 문장 전체는 마우스를 올리면 — 그냥 두면 한 줄로 화면 끝까지 뻗어서 줄을 접는다.
				// 렉카 문장은 지금 클립보드 이름을 끼운 모양으로(그림 문자는 우리 폰트에 없어 뺀다).
				const std::string tip = sherbet::sidenotice::has_clip_slot(e.text)
					? sherbet::sidenotice::fill_clip(e.text, clip_shown.empty() ? std::string("\xE2\x80\xA6") : sherbet::sidenotice::display_text(clip_shown))
					: e.text;
				ImGui::PushTextWrapPos(fs * 24.0f);
				ImGui::TextUnformatted(tip.c_str());
				ImGui::PopTextWrapPos();
				ImGui::EndTooltip();
			}
			if (i == _sherbet_side_sel && sel_moved)
				ImGui::SetScrollHereY();
			const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
			const float pad = fs * 0.4f;
			// 고른 줄 표시 — 테마의 Selectable 바탕색은 너무 옅어서 위아래 키로 고른 줄이 안 보였다(정렬 지적).
			// 강조색 바탕 + 왼쪽 막대로 직접 그린다. 마우스를 올린 줄은 옅게.
			const bool sel_row = i == _sherbet_side_sel;
			if (sel_row)
			{
				dl->AddRectFilled(a, b, sherbet::with_alpha(t.accent, 70), fs * 0.25f);
				dl->AddRectFilled(a, ImVec2(a.x + fs * 0.18f, b.y), sherbet::with_alpha(t.accent, 255), fs * 0.1f);
			}
			else if (ImGui::IsItemHovered())
			{
				dl->AddRectFilled(a, b, sherbet::with_alpha(t.accent, 28), fs * 0.25f);
			}
			// 이름 끝 '(2분)' 같은 덧붙임은 강조색으로 따로(렉카 '압류 2분전 (2분)').
			std::string main_text, note;
			sherbet::sidenotice::split_note(e.zone, main_text, note);
			const ImVec2 text_at(a.x + pad + (sel_row ? fs * 0.2f : 0.0f), a.y + (row_h - line) * 0.5f);
			dl->AddText(text_at, sel_row ? sherbet::with_alpha(t.accent, 255) : sherbet::with_alpha(t.text, 235), main_text.c_str());
			if (!note.empty())
				dl->AddText(ImVec2(text_at.x + ImGui::CalcTextSize(main_text.c_str()).x + fs * 0.3f, text_at.y), sherbet::with_alpha(t.accent, sel_row ? 170 : 220), note.c_str());
			if (many_groups && !list_mode)
			{
				const ImVec2 gs = ImGui::CalcTextSize(e.group.c_str());
				dl->AddText(ImVec2(b.x - pad - gs.x, a.y + (row_h - line) * 0.5f), sherbet::with_alpha(t.accent, 200), e.group.c_str());
			}
			ImGui::PopID();
		}
		ImGui::EndChild();
		ImGui::TextDisabled("%s", all_listed
			? "Enter \xC2\xB7 \xED\x81\xB4\xEB\xA6\xAD = \xEB\xB0\x94\xEB\xA1\x9C \xEC\x98\xAC\xEB\xA6\xAC\xEA\xB8\xB0" // "Enter · 클릭 = 바로 올리기"
			: "Enter \xEC\x98\xAC\xEB\xA6\xAC\xEA\xB8\xB0  \xC2\xB7  \xED\x81\xB4\xEB\xA6\xAD \xEB\xB3\xB5\xEC\x82\xAC"); // "Enter 올리기  ·  클릭 복사"
	}
	ImGui::End();
}

void reshade::runtime::draw_gui_sidenotice()
{
	bool modified = false;

	ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.6f);
	ImGui::TextUnformatted(ICON_FK_COMMENTS "  \xEC\x82\xAC\xEC\x9D\xB4\xEB\x93\x9C\xEA\xB3\xB5\xEC\xA7\x80"); // "사이드공지"
	ImGui::PopFont();
	ImGui::Spacing();

	// 잠긴 그룹은 판매 카드.
	for (const char *const fid : { "sidenotice_police", "sidenotice_sec", "sidenotice_tow" })
	{
		if (sherbet_feature_unlocked(fid))
			continue;
		if (const sherbet::paid::feature *const f = sherbet::paid::find(fid))
		{
			ImGui::PushID(fid);
			sherbet::begin_card("##side_lock");
			sherbet_draw_lock_header(*f);
			sherbet_draw_lock_footer(*f);
			sherbet::end_card();
			ImGui::PopID();
			ImGui::Spacing();
		}
	}
	if (!sherbet_side_any_unlocked())
		return;

	// 설정 — 열기 단축키 · 채팅 키 · 채팅창 열리는 시간
	sherbet::begin_card("##side_set");
	{
		if (sherbet_feature_unlocked("sidenotice_tow"))
			sherbet_hint("\xEB\xA0\x89\xEC\xB9\xB4\xEB\x8A\x94 \xEC\xB0\xBD\xEC\x9D\x84 \xEC\x97\xB4\xEB\xA9\xB4 \xEA\xB3\xB5\xEC\xA7\x80 \xEB\xAA\xA9\xEB\xA1\x9D\xEC\x9D\xB4 \xEB\xB0\x94\xEB\xA1\x9C \xEB\x96\xA0\xEC\x9A\x94. \xEC\x9D\xB4\xEB\xA6\x84(\xEA\xB3\xA0\xEB\xB2\x88)\xEC\x9D\x84 \xEB\xB3\xB5\xEC\x82\xAC\xED\x95\xB4 \xEB\x91\x90\xEA\xB3\xA0 \xEC\xA4\x84\xEC\x9D\x84 \xEA\xB3\xA0\xEB\xA5\xB4\xEB\xA9\xB4(Enter\xC2\xB7\xED\x81\xB4\xEB\xA6\xAD) \xEA\xB7\xB8 \xEC\x9D\xB4\xEB\xA6\x84\xEC\x9D\xB4 \xEB\x93\xA4\xEC\x96\xB4\xEA\xB0\x84 \xEB\xAC\xB8\xEC\x9E\xA5\xEC\x9D\xB4 \xEB\xB0\x94\xEB\xA1\x9C \xEC\x98\xAC\xEB\x9D\xBC\xEA\xB0\x80\xEA\xB3\xA0, \xED\x81\xB4\xEB\xA6\xBD\xEB\xB3\xB4\xEB\x93\x9C\xEB\x8A\x94 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x9D\xB4\xEB\xA6\x84\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x8F\x8C\xEC\x95\x84\xEC\x99\x80\xEC\x9A\x94."); // "렉카는 창을 열면 공지 목록이 바로 떠요. 이름(고번)을 복사해 두고 줄을 고르면(Enter·클릭) 그 이름이 들어간 문장이 바로 올라가고, 클립보드는 다시 이름으로 돌아와요."
		if (sherbet_feature_unlocked("sidenotice_police") || sherbet_feature_unlocked("sidenotice_sec"))
			sherbet_hint("\xEB\x8B\xA8\xEC\xB6\x95\xED\x82\xA4\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEA\xB2\x8C\xEC\x9E\x84 \xEC\x9C\x84\xEC\x97\x90 \xEC\x9E\x91\xEC\x9D\x80 \xEC\xB0\xBD\xEC\x9D\xB4 \xEB\x96\xA0\xEC\x9A\x94. \xEC\x9E\xA5\xEC\x86\x8C\xEB\xA5\xBC \xEB\xAA\x87 \xEA\xB8\x80\xEC\x9E\x90 \xEC\xB9\x98\xEA\xB3\xA0 Enter \xEB\xA9\xB4 \xEB\xB0\x94\xEB\xA1\x9C \xEC\x98\xAC\xEB\x9D\xBC\xEA\xB0\x80\xEA\xB3\xA0, \xEC\xA4\x84\xEC\x9D\x84 \xED\x81\xB4\xEB\xA6\xAD\xED\x95\x98\xEB\xA9\xB4 \xEB\xB3\xB5\xEC\x82\xAC\xEB\xA7\x8C \xED\x95\xB4\xEC\x9A\x94."); // "단축키를 누르면 게임 위에 작은 창이 떠요. 장소를 몇 글자 치고 Enter 면 바로 올라가고, 줄을 클릭하면 복사만 해요."
		if (_input != nullptr)
		{
			// 멀티키 칸(조준점·돋보기 프리셋과 같은 것) — 스페이스바 + ` 처럼 아무 키나 4개까지.
			if (sherbet_hotkey_box("##side_key", _sherbet_side_key, *_input, ImMax(220.0f, 12.0f * ImGui::GetFontSize())))
				modified = true;
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted("\xEC\x97\xB4\xEA\xB8\xB0 \xEB\x8B\xA8\xEC\xB6\x95\xED\x82\xA4"); // "열기 단축키"
			ImGui::SetNextItemWidth(ImMax(120.0f, 6.0f * ImGui::GetFontSize()));
			if (imgui::key_input_box("\xEC\xB1\x84\xED\x8C\x85 \xED\x82\xA4##side_chat", _sherbet_side_chat_key, *_input)) // "채팅 키"
			{
				_sherbet_side_chat_key[1] = _sherbet_side_chat_key[2] = _sherbet_side_chat_key[3] = 0; // 키 하나만
				modified = true;
			}
		}
		ImGui::SetNextItemWidth(ImMax(160.0f, 10.0f * ImGui::GetFontSize()));
		if (ImGui::SliderInt("\xEC\xB1\x84\xED\x8C\x85\xEC\xB0\xBD \xEC\x97\xB4\xEB\xA6\xAC\xEB\x8A\x94 \xEC\x8B\x9C\xEA\xB0\x84##side_delay", &_sherbet_side_delay_ms, // "채팅창 열리는 시간"
				sherbet::sidenotice::kMinChatDelayMs, sherbet::sidenotice::kMaxChatDelayMs, "%d ms", ImGuiSliderFlags_AlwaysClamp))
			modified = true;
		sherbet_hint("\xEC\xB1\x84\xED\x8C\x85 \xED\x82\xA4(T)\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB4\xEA\xB3\xA0 \xEC\xB1\x84\xED\x8C\x85\xEC\xB0\xBD\xEC\x9D\xB4 \xEC\x97\xB4\xEB\xA6\xAC\xEB\xA9\xB4 Ctrl+V, Enter \xEB\xA5\xBC \xEB\x8C\x80\xEC\x8B\xA0 \xEB\x88\x8C\xEB\x9F\xAC \xEC\xA4\x98\xEC\x9A\x94. \xEC\xB1\x84\xED\x8C\x85\xEC\xB0\xBD\xEC\x9D\xB4 \xEB\x8A\xA6\xEA\xB2\x8C \xEC\x97\xB4\xEB\xA0\xA4\xEC\x84\x9C \xEA\xB8\x80\xEC\x9E\x90\xEA\xB0\x80 \xEC\x95\x88 \xEB\x93\xA4\xEC\x96\xB4\xEA\xB0\x80\xEB\xA9\xB4 '\xEC\xB1\x84\xED\x8C\x85\xEC\xB0\xBD \xEC\x97\xB4\xEB\xA6\xAC\xEB\x8A\x94 \xEC\x8B\x9C\xEA\xB0\x84'\xEC\x9D\x84 \xEB\x8A\x98\xEB\xA0\xA4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94."); // "채팅 키(T)를 누르고 채팅창이 열리면 Ctrl+V, Enter 를 대신 눌러 줘요. 채팅창이 늦게 열려서 글자가 안 들어가면 '채팅창 열리는 시간'을 늘려 주세요."
		if (!_sherbet_side_msg.empty() && std::chrono::high_resolution_clock::now() - _sherbet_side_msg_time < std::chrono::seconds(4))
			ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(sherbet::active_theme().accent), "%s", _sherbet_side_msg.c_str());
	}
	sherbet::end_card();
	ImGui::Spacing();

	// 목록(올리기·복사 버튼)은 두지 않는다 — 쓰는 곳은 단축키 작은 창뿐이다(정렬 결정). 문장이 도착했는지만 알린다.
	if (sherbet::content_sidenotices().empty())
		ImGui::TextDisabled("%s", kSideLoading);

	if (modified)
		save_config();
}

void reshade::runtime::draw_gui_settings()
{
	bool modified = false;
	bool modified_custom_style = false;

	// SHERBET: 커스텀 조준점 설정은 「에임」 탭으로 옮겼다(에임 관련 설정을 한 곳에 모으기 위해).
	// 기존 사용자가 "설정이 사라졌다"고 느끼지 않도록 원래 자리에 안내 한 줄을 남긴다.
	ImGui::TextDisabled("%s", ICON_FK_CROSSHAIRS " \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEC\x84\xA4\xEC\xA0\x95\xEC\x9D\x80 \xEC\x99\xBC\xEC\xAA\xBD \xEC\x97\x90\xEC\x9E\x84 \xED\x83\xAD\xEC\x9C\xBC\xEB\xA1\x9C \xEC\x98\xAE\xEA\xB2\xBC\xEC\x96\xB4\xEC\x9A\x94"); // "조준점 설정은 왼쪽 에임 탭으로 옮겼어요"
	ImGui::Spacing();

	// SHERBET: 설정 탭을 알약 세그먼트로 나눈다. 예전엔 기능 5개가 화면 폭 가득한 접이식 막대로
	// 쌓이고 그 아래 리쉐이드 기본 설정 3묶음이 펼쳐져 있어 찾기 어려웠다(사용자 요청).
	// 마켓 탭과 같은 알약이다. 켜져 있는 기능 수를 알약에 붙여, 들어가 보지 않아도 알 수 있게 한다.
	// ⚠️ 번호는 config(SherbetSettingsSeg)에 저장된다 — 재배치하지 말 것.
	{
		const int on_tools = (_sherbet_mag_on ? 1 : 0) + ((_sherbet_ime_on && sherbet_feature_unlocked("imefix")) ? 1 : 0) + (_sherbet_phone_on ? 1 : 0);
		const int on_alarm = (_sherbet_alarm_on ? 1 : 0) + (_sherbet_ad_on ? 1 : 0) + (_sherbet_afk_on ? 1 : 0);
		const int on_deco = (_sherbet_bg_on && sherbet_feature_unlocked("custompicture")) ? 1 : 0;
		const auto seg_pill = [&](int idx, const char *name, int on_count) {
			// ### 로 ID 를 고정한다 — 개수가 바뀌어 글자가 달라져도 같은 버튼이다.
			char lbl[96];
			if (on_count > 0)
				std::snprintf(lbl, sizeof(lbl), "%s \xC2\xB7 %d###sseg%d", name, on_count, idx);
			else
				std::snprintf(lbl, sizeof(lbl), "%s###sseg%d", name, idx);
			if (sherbet::pill_button(lbl, _sherbet_settings_seg == idx) && _sherbet_settings_seg != idx)
			{
				_sherbet_settings_seg = idx;
				modified = true;
			}
		};
		seg_pill(0, ICON_FK_SEARCH "  " "\xED\x99\x94\xEB\xA9\xB4 \xEB\x8F\x84\xEA\xB5\xAC", on_tools); // "화면 도구"
		ImGui::SameLine();
		seg_pill(1, ICON_FK_BELL "  " "\xEC\x95\x8C\xEB\xA6\xBC", on_alarm); // "알림"
		ImGui::SameLine();
		seg_pill(2, ICON_FK_PICTURE "  " "\xEA\xBE\xB8\xEB\xAF\xB8\xEA\xB8\xB0", on_deco); // "꾸미기"
		ImGui::SameLine();
		seg_pill(3, ICON_FK_COG "  " "\xEA\xB8\xB0\xEB\xB3\xB8 \xEC\x84\xA4\xEC\xA0\x95", 0); // "기본 설정"
		ImGui::Spacing();
		ImGui::Spacing();
	}

	// SHERBET: 기능 카드 머리줄 — 제목 + 오른쪽 끝 켜기 토글 + 그 아래 상태 한 줄.
	// 접는 막대는 펼쳐야만 켜졌는지 보였다. 카드는 펼치지 않아도 상태가 보이고 바로 끄고 켤 수 있다.
	// 토글이 바뀌면 true. on 이 nullptr 이면 토글 없이 제목·상태만 그린다.
	const auto card_head = [](const char *title, const char *toggle_id, bool *on, const char *status, bool status_on) -> bool {
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(title);
		bool changed = false;
		if (on != nullptr)
		{
			const float th = ImGui::GetFrameHeight() * 0.78f; // sherbet::toggle 트랙과 같은 식
			const float tw = th * 1.85f;
			ImGui::SameLine();
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImMax(0.0f, ImGui::GetContentRegionAvail().x - tw));
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetFrameHeight() - th) * 0.5f);
			changed = sherbet::toggle(toggle_id, on);
		}
		if (status != nullptr && status[0] != '\0')
		{
			if (status_on)
				ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(sherbet::active_theme().accent), "%s", status);
			else
				ImGui::TextDisabled("%s", status);
		}
		ImGui::Spacing();
		return changed;
	};

	// SHERBET: HUD 돋보기 — 화면의 한 조각(체력·방어구 막대 등)을 확대해 크게 보여준다.
	// 게임 상태를 읽지 않는다 — 그 자리 픽셀을 확대할 뿐이다.
	if (_sherbet_settings_seg == 0)
	{
	sherbet::begin_card("##set_mag");
	{
		char mag_st[160];
		if (_sherbet_mag_picking)
			std::snprintf(mag_st, sizeof(mag_st), "%s", "\xEC\x98\x81\xEC\x97\xAD \xEC\x9E\xA1\xEB\x8A\x94 \xEC\xA4\x91"); // "영역 잡는 중"
		else if (_sherbet_mag_on && _sherbet_mag_active_preset >= 0 && _sherbet_mag_active_preset < static_cast<int>(_sherbet_mag_presets.size()))
			std::snprintf(mag_st, sizeof(mag_st), "\xEC\xBC\x9C\xEC\xA7\x90 \xC2\xB7 %.1f\xEB\xB0\xB0 \xC2\xB7 \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B %s", // "켜짐 · N배 · 프리셋 이름"
				sherbet::mag::clamp_zoom(_sherbet_mag_zoom), _sherbet_mag_presets[_sherbet_mag_active_preset].name.c_str());
		else if (_sherbet_mag_on)
			std::snprintf(mag_st, sizeof(mag_st), "\xEC\xBC\x9C\xEC\xA7\x90 \xC2\xB7 %.1f\xEB\xB0\xB0", sherbet::mag::clamp_zoom(_sherbet_mag_zoom)); // "켜짐 · N배"
		else
			std::snprintf(mag_st, sizeof(mag_st), "%s", "\xEA\xBA\xBC\xEC\xA7\x90"); // "꺼짐"
		if (card_head(ICON_FK_SEARCH "  " "\xED\x99\x94\xEB\xA9\xB4 \xEB\x8F\x8B\xEB\xB3\xB4\xEA\xB8\xB0", "##mag_on", &_sherbet_mag_on, mag_st, _sherbet_mag_on || _sherbet_mag_picking)) // "화면 돋보기"
			modified = true;

		// ⚠️ 영역은 **사용자가 직접 잡는다.** 우리가 좌표를 박으면 서버마다·해상도마다 어긋난다
		//    (FiveM HUD 는 서버 리소스가 그리고, 서버가 HUD 를 바꾸면 그날로 깨진다).
		if (sherbet::pill_button(_sherbet_mag_picking
				? ICON_FK_CANCEL "  " "\xEC\x98\x81\xEC\x97\xAD \xEC\x9E\xA1\xEA\xB8\xB0 \xEC\xB7\xA8\xEC\x86\x8C"  // "영역 잡기 취소"
				: ICON_FK_SEARCH "  " "\xEC\x98\x81\xEC\x97\xAD \xEC\x9E\xA1\xEA\xB8\xB0", _sherbet_mag_picking)) // "영역 잡기"
			_sherbet_mag_picking = !_sherbet_mag_picking;
		ImGui::SameLine();
		if (sherbet::pill_button(ICON_FK_UNDO "  " "\xEC\xB4\x88\xEA\xB8\xB0\xED\x99\x94", false)) // "초기화"
		{
			_sherbet_mag_rect = sherbet::mag::rect(); // 기본값(우하단 근처)
			_sherbet_mag_anchor[0] = 0.5f; _sherbet_mag_anchor[1] = 0.30f;
			_sherbet_mag_cap_res[0] = _sherbet_mag_cap_res[1] = 0;
			_sherbet_mag_active_preset = -1;
			modified = true;
		}

		if (_sherbet_mag_picking)
			ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s",
				ICON_FK_WARNING "  " "\xED\x99\x95\xEB\x8C\x80\xED\x95\xA0 \xEA\xB3\xB3\xEC\x9D\x84 \xEB\x93\x9C\xEB\x9E\x98\xEA\xB7\xB8\xED\x95\x98\xEC\x84\xB8\xEC\x9A\x94 \xC2\xB7 \xEC\xB7\xA8\xEC\x86\x8C\xEB\x8A\x94 \xEC\x9A\xB0\xED\x81\xB4\xEB\xA6\xAD/Esc"); // "확대할 곳을 드래그하세요 · 취소는 우클릭/Esc"

		// 해상도가 바뀌면 잡아 둔 영역이 어긋날 수 있다 — 서버 HUD 가 픽셀 고정이면 특히 그렇다.
		// 우리가 자동으로 고칠 수 없는 문제이므로(서버 구현에 달렸다) 정직하게 알리고 다시 잡게 한다.
		if (_sherbet_mag_cap_res[0] != 0 &&
			(_sherbet_mag_cap_res[0] != static_cast<int>(_width) || _sherbet_mag_cap_res[1] != static_cast<int>(_height)))
			ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s",
				ICON_FK_WARNING "  " "\xED\x95\xB4\xEC\x83\x81\xEB\x8F\x84\xEA\xB0\x80 \xEB\xB0\x94\xEB\x80\x8C\xEC\x97\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\x98\x81\xEC\x97\xAD\xEC\x9D\x84 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x9E\xA1\xEC\x95\x84 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"); // "해상도가 바뀌었어요 — 영역을 다시 잡아 주세요"

		ImGui::SetNextItemWidth(ImMax(220.0f, 9.0f * ImGui::GetFontSize()));
		if (ImGui::SliderFloat("\xEB\xB0\xB0\xEC\x9C\xA8##mag", &_sherbet_mag_zoom, 1.0f, 10.0f, "%.1fx")) // "배율"
		{
			_sherbet_mag_active_preset = -1; // 손으로 바꿨다 — 더는 그 프리셋이 아니다
			modified = true;
		}
		ImGui::SetNextItemWidth(ImMax(220.0f, 9.0f * ImGui::GetFontSize()));
		if (ImGui::SliderFloat("\xED\x88\xAC\xEB\xAA\x85\xEB\x8F\x84##mag", &_sherbet_mag_opacity, 0.2f, 1.0f, "%.2f")) // "투명도"
			modified = true;
		ImGui::SetNextItemWidth(ImMax(220.0f, 9.0f * ImGui::GetFontSize()));
		if (ImGui::SliderFloat2("\xED\x91\x9C\xEC\x8B\x9C \xEC\x9C\x84\xEC\xB9\x98##mag", _sherbet_mag_anchor, 0.0f, 1.0f, "%.2f")) // "표시 위치"
		{
			_sherbet_mag_active_preset = -1;
			modified = true;
		}

		// ── 위치 프리셋 ──────────────────────────────────────────────────
		// 영역·표시 위치·배율을 한 벌로 저장해 두고 단축키로 바꾼다(투명도는 공통이라 안 담는다).
		// 단축키 처리는 runtime.cpp 의 sherbet_handle_hotkeys() — 메뉴를 닫아도 매 프레임 돈다.
		ImGui::Spacing();
		ImGui::TextUnformatted(ICON_FK_FLOPPY "  " "\xEC\x9C\x84\xEC\xB9\x98 \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B" /* 위치 프리셋 */);
		{
			const bool full = static_cast<int>(_sherbet_mag_presets.size()) >= sherbet::mag::kMaxPresets;
			ImGui::BeginDisabled(full);
			if (sherbet::pill_button(ICON_FK_PLUS "  " "\xEC\xA7\x80\xEA\xB8\x88 \xEC\x9C\x84\xEC\xB9\x98\xEB\xA5\xBC \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEC\x9C\xBC\xEB\xA1\x9C \xEC\xA0\x80\xEC\x9E\xA5" /* 지금 위치를 프리셋으로 저장 */, false))
			{
				sherbet::mag::preset p;
				p.name = sherbet::mag::default_preset_name(static_cast<int>(_sherbet_mag_presets.size()) + 1);
				p.r = _sherbet_mag_rect;
				p.anchor[0] = _sherbet_mag_anchor[0]; p.anchor[1] = _sherbet_mag_anchor[1];
				p.zoom = _sherbet_mag_zoom;
				p.cap_res[0] = _sherbet_mag_cap_res[0]; p.cap_res[1] = _sherbet_mag_cap_res[1];
				_sherbet_mag_presets.push_back(std::move(p));
				_sherbet_mag_active_preset = static_cast<int>(_sherbet_mag_presets.size()) - 1; // 지금 상태 그대로다
				modified = true;
			}
			ImGui::EndDisabled();
			if (full)
				ImGui::TextDisabled("%s", "\xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEC\x9D\x80 \xEC\xB5\x9C\xEB\x8C\x80 50\xEA\xB0\x9C\xEA\xB9\x8C\xEC\xA7\x80\xEC\x98\x88\xEC\x9A\x94" /* 프리셋은 최대 50개까지예요 */);
		}

		if (_sherbet_mag_presets.empty())
			ImGui::TextDisabled("%s", "\xEC\xA0\x80\xEC\x9E\xA5\xEB\x90\x9C \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94" /* 저장된 프리셋이 없어요 */);

		int remove_at = -1;
		const float name_w = ImMax(120.0f, 8.0f * ImGui::GetFontSize());
		const float key_w = ImMax(150.0f, 10.0f * ImGui::GetFontSize());
		for (size_t i = 0; i < _sherbet_mag_presets.size(); ++i)
		{
			sherbet::mag::preset &p = _sherbet_mag_presets[i];
			ImGui::PushID(static_cast<int>(i));

			// 지금 이 프리셋으로 켜져 있으면 표시 — 같은 키를 한 번 더 누르면 꺼진다는 걸 알 수 있게.
			const bool active = _sherbet_mag_on && _sherbet_mag_active_preset == static_cast<int>(i);
			if (active)
			{
				ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(sherbet::active_theme().accent), "%s", ICON_FK_OK);
				ImGui::SetItemTooltip("%s", "\xEC\xA7\x80\xEA\xB8\x88 \xEC\x9D\xB4 \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEC\x9C\xBC\xEB\xA1\x9C \xEC\xBC\x9C\xEC\xA0\xB8 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94" /* 지금 이 프리셋으로 켜져 있어요 */);
			}
			else
			{
				ImGui::TextDisabled("%s", ICON_FK_CIRCLE);
			}
			ImGui::SameLine();

			char name_buf[sherbet::mag::kMaxPresetName + 16];
			std::snprintf(name_buf, sizeof(name_buf), "%s", p.name.c_str());
			ImGui::SetNextItemWidth(name_w);
			if (ImGui::InputText("##pname", name_buf, sizeof(name_buf)))
				p.name = name_buf;
			if (ImGui::IsItemDeactivatedAfterEdit())
			{
				p.name = sherbet::mag::clean_name(p.name, sherbet::mag::default_preset_name(static_cast<int>(i) + 1));
				modified = true;
			}

			ImGui::SameLine();
			if (sherbet::pill_button("\xEC\xA0\x81\xEC\x9A\xA9" /* 적용 */, active))
			{
				sherbet_apply_mag_preset(i);
				modified = true;
			}

			ImGui::SameLine();
			if (_input != nullptr && sherbet_hotkey_box("##pkey", p.key, *_input, key_w))
				modified = true;

			ImGui::SameLine();
			if (sherbet::pill_button(ICON_FK_FLOPPY, false))
			{
				p.r = _sherbet_mag_rect;
				p.anchor[0] = _sherbet_mag_anchor[0]; p.anchor[1] = _sherbet_mag_anchor[1];
				p.zoom = _sherbet_mag_zoom;
				p.cap_res[0] = _sherbet_mag_cap_res[0]; p.cap_res[1] = _sherbet_mag_cap_res[1];
				_sherbet_mag_active_preset = static_cast<int>(i);
				modified = true;
			}
			ImGui::SetItemTooltip("%s  %s", "\xEB\x8D\xAE\xEC\x96\xB4\xEC\x93\xB0\xEA\xB8\xB0" /* 덮어쓰기 */,
				"\xEC\xA7\x80\xEA\xB8\x88 \xEC\x9E\xA1\xEC\x9D\x80 \xEC\x98\x81\xEC\x97\xAD\xC2\xB7\xED\x91\x9C\xEC\x8B\x9C \xEC\x9C\x84\xEC\xB9\x98\xC2\xB7\xEB\xB0\xB0\xEC\x9C\xA8\xEB\xA1\x9C \xEB\xB0\x94\xEA\xBF\x94 \xEC\xA0\x80\xEC\x9E\xA5\xED\x95\xB4\xEC\x9A\x94" /* 지금 잡은 영역·표시 위치·배율로 바꿔 저장해요 */);

			ImGui::SameLine();
			if (sherbet::pill_button(ICON_FK_TRASH, false))
				remove_at = static_cast<int>(i);
			ImGui::SetItemTooltip("%s", "\xEC\x9D\xB4 \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B \xEC\x82\xAD\xEC\xA0\x9C" /* 이 프리셋 삭제 */);

			ImGui::PopID();
		}
		if (remove_at >= 0)
		{
			_sherbet_mag_presets.erase(_sherbet_mag_presets.begin() + remove_at);
			// 지운 것보다 뒤에 있던 '지금 프리셋' 번호는 한 칸 당긴다. 지운 게 그것이었으면 푼다.
			if (_sherbet_mag_active_preset == remove_at)
				_sherbet_mag_active_preset = -1;
			else if (_sherbet_mag_active_preset > remove_at)
				--_sherbet_mag_active_preset;
			modified = true;
		}
		sherbet_hint("\xEC\x98\x81\xEC\x97\xAD\xC2\xB7\xED\x91\x9C\xEC\x8B\x9C \xEC\x9C\x84\xEC\xB9\x98\xC2\xB7\xEB\xB0\xB0\xEC\x9C\xA8\xEC\x9D\x84 \xED\x95\x9C \xEB\xB2\x8C\xEB\xA1\x9C \xEC\xA0\x80\xEC\x9E\xA5\xED\x95\xB4\xEC\x9A\x94. \xEB\x8B\xA8\xEC\xB6\x95\xED\x82\xA4\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEA\xB7\xB8 \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEC\x9C\xBC\xEB\xA1\x9C \xEB\xB0\x94\xEB\x80\x8C\xEA\xB3\xA0, \xEA\xB0\x99\xEC\x9D\x80 \xED\x82\xA4\xEB\xA5\xBC \xED\x95\x9C \xEB\xB2\x88 \xEB\x8D\x94 \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEB\x8F\x8B\xEB\xB3\xB4\xEA\xB8\xB0\xEA\xB0\x80 \xEA\xBA\xBC\xEC\xA0\xB8\xEC\x9A\x94." /* 영역·표시 위치·배율을 한 벌로 저장해요. 단축키를 누르면 그 프리셋으로 바뀌고, 같은 키를 한 번 더 누르면 돋보기가 꺼져요. */);
		ImGui::Spacing();

		// ⚠️ 실패를 조용히 넘기지 않는다. "안 보여요" 신고를 받았을 때 원인을 즉시 가르는 줄이다
		//    (기능이 꺼짐 / 영역 미확정 / 캡처 자체가 안 됨 — 셋의 대응이 전부 다르다).
		if (_sherbet_mag_on)
		{
			if (_sherbet_mag_srv == 0)
				ImGui::TextColored(sherbet::status_color(sherbet::status::bad), "%s",
					ICON_FK_CANCEL "  " "\xED\x99\x94\xEB\xA9\xB4\xEC\x9D\x84 \xEA\xB0\x80\xEC\xA0\xB8\xEC\x98\xA4\xEC\xA7\x80 \xEB\xAA\xBB\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xED\x8C\x90\xEB\xA7\xA4\xEC\x9E\x90\xEC\x97\x90\xEA\xB2\x8C \xEC\x95\x8C\xEB\xA0\xA4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"); // "화면을 가져오지 못했어요 — 판매자에게 알려 주세요"
			else
				ImGui::TextDisabled("%s  %dx%d \xE2\x86\x92 %.0fx%.0f",
					ICON_FK_OK, _sherbet_mag_tex_w, _sherbet_mag_tex_h,
					_sherbet_mag_tex_w * sherbet::mag::clamp_zoom(_sherbet_mag_zoom),
					_sherbet_mag_tex_h * sherbet::mag::clamp_zoom(_sherbet_mag_zoom));
		}

		sherbet_hint("\xED\x99\x94\xEB\xA9\xB4\xEC\x9D\x98 \xED\x95\x9C \xEA\xB3\xB3\xEC\x9D\x84 \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C \xED\x81\xAC\xEA\xB2\x8C \xEB\xB3\xB4\xEC\x97\xAC\xEC\xA4\x8D\xEB\x8B\x88\xEB\x8B\xA4. \xEC\xB2\xB4\xEB\xA0\xA5\xC2\xB7\xEB\xB0\xA9\xEC\x96\xB4\xEA\xB5\xAC \xEB\xA7\x89\xEB\x8C\x80\xEC\xB2\x98\xEB\xB0\x8D \xEC\x9E\x91\xEC\x95\x84\xEC\x84\x9C \xEC\x95\x88 \xEB\xB3\xB4\xEC\x9D\xB4\xEB\x8A\x94 \xEA\xB2\x83\xEC\x9D\x84 \xED\x81\xAC\xEA\xB2\x8C \xEB\x9D\x84\xEC\x9A\xB8 \xEB\x95\x8C \xEC\x93\xB0\xEC\x84\xB8\xEC\x9A\x94."); // "화면의 한 곳을 그대로 크게 보여줍니다. 체력·방어구 막대처럼 작아서 안 보이는 것을 크게 띄울 때 쓰세요."
	}
	sherbet::end_card();

	// SHERBET: 한글 키밀림 방지(sherbet_ime.hpp). 입력기 전환 자체는 input_windows.cpp 가 창 스레드에서 한다.
	// 유료(imefix) — 잠겨 있으면 진열 카드(미리보기 + 구매 안내)만, 열려 있으면 진짜 카드.
	ImGui::Spacing();
	if (!sherbet_feature_unlocked("imefix"))
	{
		if (const sherbet::paid::feature *const ime_f = sherbet::paid::find("imefix"))
			sherbet_draw_ime_lock_card(*ime_f);
	}
	else
	{
	sherbet::begin_card("##set_ime");
	{
		std::string ime_st;
		if (_sherbet_ime_on)
		{
			std::string chat_keys; // "T·F7·F9·F10" — 채팅 키 목록
			for (const unsigned int k : _sherbet_ime_chat_keys.k)
				if (k != 0)
					chat_keys += (chat_keys.empty() ? "" : "\xC2\xB7") + input::key_name(k);
			if (_sherbet_ime_korean_on_chat && !chat_keys.empty())
				ime_st = std::string("\xEC\xBC\x9C\xEC\xA7\x90 \xC2\xB7 ") + chat_keys + // "켜짐 · " + 키
					" \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xED\x95\x9C\xEA\xB8\x80, Enter\xC2\xB7" "Esc \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEC\x98\x81\xEB\xAC\xB8"; // " 누르면 한글, Enter·Esc 누르면 영문"
			else
				ime_st = "\xEC\xBC\x9C\xEC\xA7\x90 \xC2\xB7 Enter\xC2\xB7" "Esc \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEC\x98\x81\xEB\xAC\xB8"; // "켜짐 · Enter·Esc 누르면 영문"
			const int ime_mode = _input != nullptr ? _input->sherbet_ime_mode() : -1;
			if (ime_mode == 1)
				ime_st += " \xC2\xB7 \xEC\xA7\x80\xEA\xB8\x88 \xED\x95\x9C\xEA\xB8\x80"; // " · 지금 한글"
			else if (ime_mode == 0)
				ime_st += " \xC2\xB7 \xEC\xA7\x80\xEA\xB8\x88 \xEC\x98\x81\xEB\xAC\xB8"; // " · 지금 영문"
		}
		else
		{
			ime_st = "\xEA\xBA\xBC\xEC\xA7\x90"; // "꺼짐"
		}
		if (card_head(ICON_FK_KEYBOARD "  " "\xED\x95\x9C\xEA\xB8\x80 \xED\x82\xA4\xEB\xB0\x80\xEB\xA6\xBC \xEB\xB0\xA9\xEC\xA7\x80", "##ime_on", &_sherbet_ime_on, ime_st.c_str(), _sherbet_ime_on)) // "한글 키밀림 방지"
		{
			if (_sherbet_ime_on && _input != nullptr)
				_input->sherbet_ime_request_english(); // 켜는 순간부터 영문으로(메뉴를 닫고 마우스를 움직이면 적용)
			modified = true;
		}

		if (ImGui::Checkbox("\xEC\xB1\x84\xED\x8C\x85 \xEC\x97\xB4 \xEB\x95\x8C \xED\x95\x9C\xEA\xB8\x80\xEB\xA1\x9C \xEB\xB0\x94\xEA\xBE\xB8\xEA\xB8\xB0##ime", &_sherbet_ime_korean_on_chat)) // "채팅 열 때 한글로 바꾸기"
			modified = true;
		if (ImGui::Checkbox("\xED\x99\x94\xEB\xA9\xB4 \xEC\x9C\x84\xEC\xAA\xBD \xEA\xB0\x80\xEC\x9A\xB4\xEB\x8D\xB0\xEC\x97\x90 \xED\x95\x9C\xEA\xB8\x80/\xEC\x98\x81\xEB\xAC\xB8 \xED\x91\x9C\xEC\x8B\x9C##ime_show", &_sherbet_ime_show)) // "화면 위쪽 가운데에 한글/영문 표시"
			modified = true;
		if (_sherbet_ime_show)
		{
			ImGui::SameLine();
			if (sherbet::pill_button(ICON_FK_REFRESH "  " "\xEC\x9C\x84\xEC\xB9\x98 \xEC\xB4\x88\xEA\xB8\xB0\xED\x99\x94##ime_pos", false)) // "위치 초기화"
			{
				_sherbet_ime_pos[0] = 0.5f;
				_sherbet_ime_pos[1] = 0.012f;
				modified = true;
			}
			sherbet_hint("\xEB\xA9\x94\xEB\x89\xB4\xEB\xA5\xBC \xEC\x97\xB0 \xEC\xB1\x84\xEB\xA1\x9C \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\x98 \xED\x95\x9C\xEA\xB8\x80/\xEC\x98\x81\xEB\xAC\xB8 \xED\x91\x9C\xEC\x8B\x9C\xEB\xA5\xBC \xEB\x81\x8C\xEC\x96\xB4\xEC\x84\x9C \xEC\x9B\x90\xED\x95\x98\xEB\x8A\x94 \xEA\xB3\xB3\xEC\x9C\xBC\xEB\xA1\x9C \xEC\x98\xAE\xEA\xB8\xB8 \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94."); // "메뉴를 연 채로 화면의 한글/영문 표시를 끌어서 원하는 곳으로 옮길 수 있어요."
		}

		// 귓속말 — 채팅을 연 뒤 마우스로 여는 창. Enter 로 보내도 안 닫혀서, 그 창에서는 Enter 에도 한글을 유지한다.
		// 리쉐이드는 게임 화면을 못 읽으므로 귓속말 버튼 자리를 한 번 잡아 둔다(표시를 끌어다 놓는 화면).
		{
			const bool whisper_set = _sherbet_ime_whisper_area[2] > 0.0f && _sherbet_ime_whisper_area[3] > 0.0f;
			bool whisper_place = false;
			if (ImGui::Checkbox("\xEA\xB7\x93\xEC\x86\x8D\xEB\xA7\x90 \xEC\xB0\xBD\xEC\x97\x90\xEC\x84\x9C\xEB\x8A\x94 Enter \xEB\xA5\xBC \xEB\x88\x8C\xEB\x9F\xAC\xEB\x8F\x84 \xED\x95\x9C\xEA\xB8\x80 \xEC\x9C\xA0\xEC\xA7\x80##ime_whisper", &_sherbet_ime_whisper_on)) // "귓속말 창에서는 Enter 를 눌러도 한글 유지"
			{
				whisper_place = _sherbet_ime_whisper_on && !whisper_set; // 처음 켰으면 바로 자리부터 잡는다
				modified = true;
			}
			if (_sherbet_ime_whisper_on)
			{
				ImGui::SameLine();
				whisper_place |= sherbet::pill_button(ICON_FK_COMMENT "  " "\xEA\xB7\x93\xEC\x86\x8D\xEB\xA7\x90 \xEB\xB2\x84\xED\x8A\xBC \xEC\x9E\x90\xEB\xA6\xAC \xEC\x9E\xA1\xEA\xB8\xB0##ime_whisper_place", false); // "귓속말 버튼 자리 잡기"
				sherbet_hint(whisper_set
					? "\xEC\xB1\x84\xED\x8C\x85(T)\xEC\x9D\x84 \xEC\x97\xB0 \xEB\x92\xA4 \xEC\x9E\xA1\xEC\x95\x84 \xEB\x91\x94 \xEC\x9E\x90\xEB\xA6\xAC(\xEA\xB7\x93\xEC\x86\x8D\xEB\xA7\x90 \xEB\xB2\x84\xED\x8A\xBC)\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEA\xB7\x93\xEC\x86\x8D\xEB\xA7\x90\xEB\xA1\x9C \xEB\xB4\x90\xEC\x9A\x94. \xEA\xB7\xB8 \xEC\xB0\xBD\xEC\x97\x90\xEC\x84\x9C\xEB\x8A\x94 Enter \xEB\xA1\x9C \xEB\xB3\xB4\xEB\x82\xB4\xEB\x8F\x84 \xED\x95\x9C\xEA\xB8\x80 \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C\xEC\x98\x88\xEC\x9A\x94. Esc \xEB\xA1\x9C \xEB\x8B\xAB\xEA\xB1\xB0\xEB\x82\x98, \xEB\x8B\xAB\xEA\xB3\xA0 \xEB\x82\x98\xEC\x84\x9C \xEC\x9B\x80\xEC\xA7\x81\xEC\x9D\xB4\xEB\xA9\xB4 \xEC\x98\x81\xEB\xAC\xB8\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x8F\x8C\xEC\x95\x84\xEA\xB0\x80\xEC\x9A\x94." // "채팅(T)을 연 뒤 잡아 둔 자리(귓속말 버튼)를 누르면 귓속말로 봐요. 그 창에서는 Enter 로 보내도 한글 그대로예요. Esc 로 닫거나, 닫고 나서 움직이면 영문으로 돌아가요."
					: "\xEC\x95\x84\xEC\xA7\x81 \xEA\xB7\x93\xEC\x86\x8D\xEB\xA7\x90 \xEB\xB2\x84\xED\x8A\xBC \xEC\x9E\x90\xEB\xA6\xAC\xEB\xA5\xBC \xEC\x95\x88 \xEC\x9E\xA1\xEC\x95\x98\xEC\x96\xB4\xEC\x9A\x94. \xEA\xB2\x8C\xEC\x9E\x84\xEC\x97\x90\xEC\x84\x9C \xEC\xB1\x84\xED\x8C\x85(T)\xEC\x9D\x84 \xEC\x97\xB4\xEC\x96\xB4 \xEA\xB7\x93\xEC\x86\x8D\xEB\xA7\x90 \xEB\xB2\x84\xED\x8A\xBC\xEC\x9D\xB4 \xEB\xB3\xB4\xEC\x9D\xB4\xEA\xB2\x8C \xED\x95\x9C \xEB\x92\xA4 [\xEA\xB7\x93\xEC\x86\x8D\xEB\xA7\x90 \xEB\xB2\x84\xED\x8A\xBC \xEC\x9E\x90\xEB\xA6\xAC \xEC\x9E\xA1\xEA\xB8\xB0]\xEB\xA5\xBC \xEB\x88\x8C\xEB\x9F\xAC \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94."); // "아직 귓속말 버튼 자리를 안 잡았어요. 게임에서 채팅(T)을 열어 귓속말 버튼이 보이게 한 뒤 [귓속말 버튼 자리 잡기]를 눌러 주세요."
			}
			if (whisper_place)
			{
				_sherbet_ime_whisper_placing = true;
				_sherbet_ime_whisper_intro = 0.0f;
			}
		}
		if (_input != nullptr)
		{
			// 채팅 키 목록 — 채팅(T)·무전(F7)·이모트(F9)·치장(F10) 처럼 글을 치는 창을 여는 키들.
			// 칸마다 키 하나(Ctrl 등 조합 무시), 휴지통으로 지우고 [+ 키 추가] 로 빈칸을 늘린다(최대 8).
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted("\xEC\xB1\x84\xED\x8C\x85 \xED\x82\xA4"); // "채팅 키"
			const float box_w = ImMax(90.0f, 5.0f * ImGui::GetFontSize());
			const float row_w = box_w + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x * 2.0f;
			int remove = -1;
			_sherbet_ime_key_rows = ImClamp(_sherbet_ime_key_rows, 0, sherbet::ime::kMaxChatKeys);
			for (int i = 0; i < _sherbet_ime_key_rows; ++i)
			{
				ImGui::PushID(i);
				if (i != 0 && ImGui::GetContentRegionAvail().x > row_w)
					ImGui::SameLine();
				unsigned int key[4] = { _sherbet_ime_chat_keys.k[i], 0, 0, 0 };
				ImGui::SetNextItemWidth(box_w);
				if (imgui::key_input_box("##ime_key", key, *_input))
				{
					// 이미 목록에 있는 키면 받지 않는다(같은 키 두 칸은 의미가 없다)
					if (key[0] == 0 || !sherbet::ime::is_chat_key(key[0], _sherbet_ime_chat_keys))
						_sherbet_ime_chat_keys.k[i] = key[0];
					modified = true;
				}
				ImGui::SameLine(0.0f, 2.0f);
				if (ImGui::Button(ICON_FK_TRASH, ImVec2(ImGui::GetFrameHeight(), 0.0f)))
					remove = i;
				ImGui::PopID();
			}
			if (remove >= 0)
			{
				for (int i = remove; i + 1 < sherbet::ime::kMaxChatKeys; ++i)
					_sherbet_ime_chat_keys.k[i] = _sherbet_ime_chat_keys.k[i + 1];
				_sherbet_ime_chat_keys.k[sherbet::ime::kMaxChatKeys - 1] = 0;
				--_sherbet_ime_key_rows;
				modified = true;
			}
			if (_sherbet_ime_key_rows < sherbet::ime::kMaxChatKeys &&
				sherbet::pill_button(ICON_FK_PLUS "  " "\xED\x82\xA4 \xEC\xB6\x94\xEA\xB0\x80##ime_add", false)) // "키 추가"
			{
				_sherbet_ime_chat_keys.k[_sherbet_ime_key_rows] = 0; // 빈칸 — 눌러서 키를 지정한다
				++_sherbet_ime_key_rows;
			}
			sherbet_hint("\xEC\xB1\x84\xED\x8C\x85\xC2\xB7\xEC\x9D\xB4\xEB\xAA\xA8\xED\x8A\xB8\xC2\xB7\xEC\xB9\x98\xEC\x9E\xA5\xEC\xB2\x98\xEB\x9F\xBC \xEA\xB8\x80\xEC\x9D\x84 \xEC\xB9\x98\xEB\x8A\x94 \xEC\xB0\xBD\xEC\x9D\x84 \xEC\x97\xAC\xEB\x8A\x94 \xED\x82\xA4\xEB\xA5\xBC \xEB\x84\xA3\xEC\x96\xB4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94. \xEC\x9D\xB4 \xED\x82\xA4\xEB\xA1\x9C \xEC\x97\xB4\xEB\xA9\xB4 \xED\x95\x9C\xEA\xB8\x80, Enter\xC2\xB7" "Esc \xEB\xA1\x9C \xEB\x8B\xAB\xEC\x9C\xBC\xEB\xA9\xB4 \xEC\x98\x81\xEB\xAC\xB8\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94. F\xED\x82\xA4\xEB\xA1\x9C \xEC\x97\xB0 \xEC\xB0\xBD\xEC\x9D\x80 \xEA\xB0\x99\xEC\x9D\x80 F\xED\x82\xA4\xEB\xA5\xBC \xEB\x8B\xA4\xEC\x8B\x9C \xEB\x88\x8C\xEB\x9F\xAC \xEB\x8B\xAB\xEC\x95\x84\xEB\x8F\x84 \xEC\x98\x81\xEB\xAC\xB8\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x8F\x8C\xEC\x95\x84\xEC\x99\x80\xEC\x9A\x94."); // "채팅·이모트·치장처럼 글을 치는 창을 여는 키를 넣어 주세요. 이 키로 열면 한글, Enter·Esc 로 닫으면 영문이에요. F키로 연 창은 같은 F키를 다시 눌러 닫아도 영문으로 돌아와요."
		}

		sherbet_hint("\xED\x95\x9C\xEA\xB8\x80 \xEC\x83\x81\xED\x83\x9C\xEB\xA1\x9C \xEB\xAC\xB4\xEB\xB9\x99\xEC\x9D\x84 \xEC\xB9\x98\xEB\xA9\xB4 \xED\x82\xA4\xEA\xB0\x80 \xEC\x9E\x85\xEB\xA0\xA5\xEA\xB8\xB0\xEB\xA5\xBC \xED\x95\x9C \xEB\xB2\x88 \xEA\xB1\xB0\xEC\xB3\x90 \xEB\x93\xA4\xEC\x96\xB4\xEA\xB0\x80\xEC\x84\x9C \xEB\xB0\x80\xEB\xA6\xB4 \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94. \xED\x8F\x89\xEC\x86\x8C\xEC\x97\x94 \xEC\x98\x81\xEB\xAC\xB8\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x91\x90\xEA\xB3\xA0, \xEC\xB1\x84\xED\x8C\x85 \xED\x82\xA4\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xED\x95\x9C\xEA\xB8\x80, Enter\xEB\x82\x98 Esc\xEB\xA1\x9C \xEC\xB1\x84\xED\x8C\x85\xEC\x9D\x84 \xEB\x81\x9D\xEB\x82\xB4\xEB\xA9\xB4 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x98\x81\xEB\xAC\xB8\xEC\x9C\xBC\xEB\xA1\x9C \xEB\xB0\x94\xEA\xBF\x94 \xEC\xA4\x98\xEC\x9A\x94."); // "한글 상태로 무빙을 치면 키가 입력기를 한 번 거쳐 들어가서 밀릴 수 있어요. 평소엔 영문으로 두고, 채팅 키를 누르면 한글, Enter나 Esc로 채팅을 끝내면 다시 영문으로 바꿔 줘요."
		sherbet_hint("\xEA\xB7\xB8\xEB\x9E\x98\xEB\x8F\x84 \xEB\xB0\x80\xEB\xA6\xAC\xEB\xA9\xB4 \xEC\x9C\x88\xEB\x8F\x84\xEC\x9A\xB0 \xEC\x84\xA4\xEC\xA0\x95 > \xEC\x8B\x9C\xEA\xB0\x84 \xEB\xB0\x8F \xEC\x96\xB8\xEC\x96\xB4 > \xEC\x96\xB8\xEC\x96\xB4 \xEB\xB0\x8F \xEC\xA7\x80\xEC\x97\xAD > \xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4 \xEC\x98\xB5\xEC\x85\x98 > Microsoft \xEC\x9E\x85\xEB\xA0\xA5\xEA\xB8\xB0\xEC\x97\x90\xEC\x84\x9C '\xEC\x9D\xB4\xEC\xA0\x84 \xEB\xB2\x84\xEC\xA0\x84\xEC\x9D\x98 Microsoft IME'\xEB\xA5\xBC \xEC\xBC\x9C \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94."); // "그래도 밀리면 윈도우 설정 > 시간 및 언어 > 언어 및 지역 > 한국어 옵션 > Microsoft 입력기에서 '이전 버전의 Microsoft IME'를 켜 보세요."
	}
	sherbet::end_card();
	} // imefix 열림

	// SHERBET: 휴대폰 커서(sherbet_phone.hpp) — K 로 휴대폰을 열면 왼쪽 Alt 를 대신 눌러 커서를 켠다. 무료(잠금 없음).
	// 판정·키 보내기는 sherbet_phone_tick() 이 early-out 위에서 한다. 여기는 켜고 끄기만.
	ImGui::Spacing();
	sherbet::begin_card("##set_phone");
	{
		if (card_head(ICON_FK_MOBILE "  " "\xED\x9C\xB4\xEB\x8C\x80\xED\x8F\xB0 \xEC\x97\xB4 \xEB\x95\x8C \xEC\xBB\xA4\xEC\x84\x9C \xEC\xBC\x9C\xEA\xB8\xB0", "##phone_on", &_sherbet_phone_on, // "휴대폰 열 때 커서 켜기"
				_sherbet_phone_on
					? "\xEC\xBC\x9C\xEC\xA7\x90 \xC2\xB7 K \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEC\x99\xBC\xEC\xAA\xBD Alt \xEC\x9E\x90\xEB\x8F\x99" // "켜짐 · K 누르면 왼쪽 Alt 자동"
					: "\xEA\xBA\xBC\xEC\xA7\x90", // "꺼짐"
				_sherbet_phone_on))
			modified = true;
		sherbet_hint("K \xEB\xA1\x9C \xED\x9C\xB4\xEB\x8C\x80\xED\x8F\xB0\xEC\x9D\x84 \xEC\x97\xB4\xEB\xA9\xB4 \xEC\x99\xBC\xEC\xAA\xBD Alt \xEB\xA5\xBC \xEB\x8C\x80\xEC\x8B\xA0 \xEB\x88\x8C\xEB\x9F\xAC \xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4 \xEC\xBB\xA4\xEC\x84\x9C\xEB\xA5\xBC \xEC\xBC\x9C \xEC\xA4\x98\xEC\x9A\x94. \xEC\xB1\x84\xED\x8C\x85\xEC\x9D\x84 \xEC\xB9\x98\xEB\x8A\x94 \xEC\xA4\x91\xEC\x9D\xB4\xEA\xB1\xB0\xEB\x82\x98 \xEC\xBB\xA4\xEC\x84\x9C\xEA\xB0\x80 \xEC\x9D\xB4\xEB\xAF\xB8 \xEB\x96\xA0 \xEC\x9E\x88\xEC\x9C\xBC\xEB\xA9\xB4 \xEB\x88\x84\xEB\xA5\xB4\xEC\xA7\x80 \xEC\x95\x8A\xEC\x95\x84\xEC\x9A\x94."); // "K 로 휴대폰을 열면 왼쪽 Alt 를 대신 눌러 마우스 커서를 켜 줘요. 채팅을 치는 중이거나 커서가 이미 떠 있으면 누르지 않아요."
	}
	sherbet::end_card();
	}

	// SHERBET: 알림 세그먼트 — 일일 알림·광고알리미·자리비움 알리미. 창이 넓으면 카드를 두 장씩 나란히 둔다.
	if (_sherbet_settings_seg == 1)
	{
	const bool alarm_two_col = ImGui::GetContentRegionAvail().x >= 40.0f * ImGui::GetFontSize() &&
		ImGui::BeginTable("##set_alarm_grid", 2, ImGuiTableFlags_SizingStretchSame);
	if (alarm_two_col)
		ImGui::TableNextColumn();

	// SHERBET: 일일 알림 — 정한 시각에 화면에 한 줄 띄운다(상시 표시 아님, 몇 초 뒤 사라진다).
	// FiveM RP 는 알트탭이 곧 죽음이라 게임 밖 알림은 아무도 못 본다.
	sherbet::begin_card("##set_alarm");
	{
		char alarm_st[96];
		std::snprintf(alarm_st, sizeof(alarm_st), "%s \xC2\xB7 \xEB\xA7\xA4\xEC\x9D\xBC %02d:%02d", // "켜짐/꺼짐 · 매일 HH:MM"
			_sherbet_alarm_on ? "\xEC\xBC\x9C\xEC\xA7\x90" : "\xEA\xBA\xBC\xEC\xA7\x90", _sherbet_alarm_hour, _sherbet_alarm_min);
		if (card_head(ICON_FK_BELL "  " "\xEC\x9D\xBC\xEC\x9D\xBC \xEC\x95\x8C\xEB\xA6\xBC", "##alarm_on", &_sherbet_alarm_on, alarm_st, _sherbet_alarm_on)) // "일일 알림"
			modified = true;

		ImGui::SetNextItemWidth(ImMax(90.0f, 4.0f * ImGui::GetFontSize()));
		if (ImGui::DragInt("##alarmh", &_sherbet_alarm_hour, 0.1f, 0, 23, "%02d\xEC\x8B\x9C")) // "..시"
			modified = true;
		ImGui::SameLine();
		ImGui::SetNextItemWidth(ImMax(90.0f, 4.0f * ImGui::GetFontSize()));
		if (ImGui::DragInt("##alarmm", &_sherbet_alarm_min, 0.1f, 0, 59, "%02d\xEB\xB6\x84")) // "..분"
			modified = true;
		sherbet::alarm::clamp_time(_sherbet_alarm_hour, _sherbet_alarm_min);

		ImGui::SetNextItemWidth(ImMax(220.0f, 9.0f * ImGui::GetFontSize()));
		char alarm_buf[128];
		std::snprintf(alarm_buf, sizeof(alarm_buf), "%s", _sherbet_alarm_text.c_str());
		if (ImGui::InputTextWithHint("##alarmtext",
				"\xEC\x9D\xBC\xEC\x9D\xBC\xEB\xB3\xB4\xEC\x83\x81\xEC\x9D\x84 \xEB\xB0\x9B\xEC\x95\x84\xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94!", // 기본 문구를 힌트로
				alarm_buf, sizeof(alarm_buf)))
		{
			_sherbet_alarm_text = alarm_buf;
			modified = true;
		}

		// ⚠️ 테스트 버튼 — 이게 없으면 판매자도 구매자도 **밤 11시 50분까지 기다려야만**
		//    알림이 어떻게 생겼는지 볼 수 있다. 실제 발화와 **같은 길**(remaining)로 띄운다.
		ImGui::SameLine();
		if (sherbet::pill_button(ICON_FK_BELL "  " "\xED\x85\x8C\xEC\x8A\xA4\xED\x8A\xB8", false)) // "테스트"
			_sherbet_alarm.remaining = ImMax(1.0f, _sherbet_alarm_secs);

		sherbet_hint("\xEC\xA0\x95\xED\x95\x9C \xEC\x8B\x9C\xEA\xB0\x81\xEC\x97\x90 \xED\x99\x94\xEB\xA9\xB4 \xEC\x9C\x84\xEC\xAA\xBD\xEC\x97\x90 \xEC\x9E\xA0\xEC\x8B\x9C \xEB\x9C\xB0\xEB\x8B\xA4\xEA\xB0\x80 \xEC\x82\xAC\xEB\x9D\xBC\xEC\xA0\xB8\xEC\x9A\x94. \xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEB\xA5\xBC \xEB\x8B\xAB\xEC\x95\x84 \xEB\x91\x94 \xEC\xA4\x91\xEC\x97\x90\xEB\x8F\x84 \xEB\xB3\xB4\xEC\x97\xAC\xEC\x9A\x94."); // "정한 시각에 화면 위쪽에 잠시 떴다가 사라져요. 오버레이를 닫아 둔 중에도 보여요."
	}
	sherbet::end_card();

	if (alarm_two_col)
		ImGui::TableNextColumn();
	else
		ImGui::Spacing();

	// SHERBET: 광고알리미 — 광고 채팅 쿨타임마다 화면에 한 줄 띄운다(일일 알림과 같은 모양).
	// 채팅을 대신 치지 않는다. 알려 주기만 한다.
	sherbet::begin_card("##set_ad");
	{
		const double ad_now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();

		// 상태 줄: "켜짐 · 2분마다 · 다음 알림까지 1:23" / "꺼짐 · 2분마다"
		char ad_every[48];
		const int ad_im = _sherbet_ad_interval / 60, ad_is = _sherbet_ad_interval % 60;
		if (ad_im > 0 && ad_is > 0)
			std::snprintf(ad_every, sizeof(ad_every), "%d\xEB\xB6\x84 %d\xEC\xB4\x88\xEB\xA7\x88\xEB\x8B\xA4", ad_im, ad_is); // "N분 N초마다"
		else if (ad_im > 0)
			std::snprintf(ad_every, sizeof(ad_every), "%d\xEB\xB6\x84\xEB\xA7\x88\xEB\x8B\xA4", ad_im); // "N분마다"
		else
			std::snprintf(ad_every, sizeof(ad_every), "%d\xEC\xB4\x88\xEB\xA7\x88\xEB\x8B\xA4", ad_is); // "N초마다"
		char ad_st[128];
		const int ad_left = sherbet::adalarm::seconds_left(_sherbet_ad, ad_now);
		if (_sherbet_ad_on && ad_left >= 0)
			std::snprintf(ad_st, sizeof(ad_st), "\xEC\xBC\x9C\xEC\xA7\x90 \xC2\xB7 %s \xC2\xB7 \xEB\x8B\xA4\xEC\x9D\x8C \xEC\x95\x8C\xEB\xA6\xBC\xEA\xB9\x8C\xEC\xA7\x80 %d:%02d", // "켜짐 · N분마다 · 다음 알림까지 m:ss"
				ad_every, ad_left / 60, ad_left % 60);
		else
			std::snprintf(ad_st, sizeof(ad_st), "%s \xC2\xB7 %s", _sherbet_ad_on ? "\xEC\xBC\x9C\xEC\xA7\x90" : "\xEA\xBA\xBC\xEC\xA7\x90", ad_every); // "켜짐/꺼짐 · N분마다"

		if (card_head(ICON_FK_BULLHORN "  " "\xEA\xB4\x91\xEA\xB3\xA0\xEC\x95\x8C\xEB\xA6\xAC\xEB\xAF\xB8", "##ad_on", &_sherbet_ad_on, ad_st, _sherbet_ad_on)) // "광고알리미"
		{
			// 켜는 순간부터 센다. 오버레이가 닫혀 판정이 안 돈 사이에 남은 옛 값으로 바로 울리지 않게.
			if (_sherbet_ad_on)
				sherbet::adalarm::restart(_sherbet_ad, ad_now, _sherbet_ad_interval);
			modified = true;
		}

		// 간격 — 분과 초로 나눠 고른다. 바꾸면 지금부터 새 간격으로 다시 센다.
		int ad_m = _sherbet_ad_interval / 60, ad_s = _sherbet_ad_interval % 60;
		bool ad_changed = false;
		ImGui::SetNextItemWidth(ImMax(90.0f, 4.0f * ImGui::GetFontSize()));
		ad_changed |= ImGui::DragInt("##adm", &ad_m, 0.1f, 0, 60, "%d\xEB\xB6\x84"); // "..분"
		ImGui::SameLine();
		ImGui::SetNextItemWidth(ImMax(90.0f, 4.0f * ImGui::GetFontSize()));
		ad_changed |= ImGui::DragInt("##ads", &ad_s, 0.2f, 0, 59, "%02d\xEC\xB4\x88"); // "..초"
		if (ad_changed)
		{
			_sherbet_ad_interval = sherbet::adalarm::clamp_interval(ImClamp(ad_m, 0, 60) * 60 + ImClamp(ad_s, 0, 59));
			if (_sherbet_ad_on)
				sherbet::adalarm::restart(_sherbet_ad, ad_now, _sherbet_ad_interval);
			modified = true;
		}

		ImGui::SetNextItemWidth(ImMax(220.0f, 9.0f * ImGui::GetFontSize()));
		char ad_buf[256];
		std::snprintf(ad_buf, sizeof(ad_buf), "%s", _sherbet_ad_text.c_str());
		if (ImGui::InputTextWithHint("##adtext",
				"\xEA\xB4\x91\xEA\xB3\xA0 \xEC\xB1\x84\xED\x8C\x85\xEC\x9D\x84 \xEC\x98\xAC\xEB\xA0\xA4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94!", // 기본 문구를 힌트로
				ad_buf, sizeof(ad_buf)))
		{
			_sherbet_ad_text = ad_buf;
			modified = true;
		}

		// 테스트 — 간격을 기다리지 않고 모양을 본다. 실제 발화와 같은 길(show.remaining)로 띄운다.
		ImGui::SameLine();
		if (sherbet::pill_button(ICON_FK_BULLHORN "  " "\xED\x85\x8C\xEC\x8A\xA4\xED\x8A\xB8##ad", false)) // "테스트"
			_sherbet_ad.show.remaining = ImMax(1.0f, _sherbet_ad_secs);

		// 광고를 막 올렸을 때 누른다 — 서버 쿨타임과 딱 맞춰진다(남은 시간은 머리줄 상태에 보인다).
		if (_sherbet_ad_on)
		{
			ImGui::SameLine();
			if (sherbet::pill_button(ICON_FK_REFRESH "  " "\xEB\x8B\xA4\xEC\x8B\x9C \xEC\x84\xB8\xEA\xB8\xB0##ad", false)) // "다시 세기"
				sherbet::adalarm::restart(_sherbet_ad, ad_now, _sherbet_ad_interval);
		}

		if (ImGui::Checkbox("\xEB\x82\xA8\xEC\x9D\x80 \xEC\x8B\x9C\xEA\xB0\x84\xEC\x9D\x84 \xED\x99\x94\xEB\xA9\xB4\xEC\x97\x90 \xED\x91\x9C\xEC\x8B\x9C##ad_show", &_sherbet_ad_show)) // "남은 시간을 화면에 표시"
			modified = true;
		if (_sherbet_ad_show)
			sherbet_hint("\xEB\xA9\x94\xEB\x89\xB4\xEB\xA5\xBC \xEC\x97\xB0 \xEC\xB1\x84\xEB\xA1\x9C \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\x98 \xEB\x82\xA8\xEC\x9D\x80 \xEC\x8B\x9C\xEA\xB0\x84 \xED\x91\x9C\xEC\x8B\x9C\xEB\xA5\xBC \xEB\x81\x8C\xEC\x96\xB4\xEC\x84\x9C \xEC\x9B\x90\xED\x95\x98\xEB\x8A\x94 \xEA\xB3\xB3\xEC\x9C\xBC\xEB\xA1\x9C \xEC\x98\xAE\xEA\xB8\xB8 \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94."); // "메뉴를 연 채로 화면의 남은 시간 표시를 끌어서 원하는 곳으로 옮길 수 있어요."

		sherbet_hint("\xEC\xA0\x95\xED\x95\x9C \xEA\xB0\x84\xEA\xB2\xA9\xEB\xA7\x88\xEB\x8B\xA4 \xED\x99\x94\xEB\xA9\xB4 \xEC\x9C\x84\xEC\xAA\xBD\xEC\x97\x90 \xEC\x9E\xA0\xEC\x8B\x9C \xEB\x96\xB4\xEB\x8B\xA4\xEA\xB0\x80 \xEC\x82\xAC\xEB\x9D\xBC\xEC\xA0\xB8\xEC\x9A\x94. \xEA\xB4\x91\xEA\xB3\xA0\xEB\xA5\xBC \xEC\x98\xAC\xEB\xA6\xB0 \xEC\xA7\x81\xED\x9B\x84 '\xEB\x8B\xA4\xEC\x8B\x9C \xEC\x84\xB8\xEA\xB8\xB0'\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB4\xEB\xA9\xB4 \xEC\xBF\xA8\xED\x83\x80\xEC\x9E\x84\xEC\x97\x90 \xEB\x94\xB1 \xEB\xA7\x9E\xEC\xB6\xB0\xEC\xA0\xB8\xEC\x9A\x94. \xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEB\xA5\xBC \xEB\x8B\xAB\xEC\x95\x84 \xEB\x91\x94 \xEC\xA4\x91\xEC\x97\x90\xEB\x8F\x84 \xEB\xB3\xB4\xEC\x97\xAC\xEC\x9A\x94."); // "정한 간격마다 화면 위쪽에 잠시 떴다가 사라져요. 광고를 올린 직후 '다시 세기'를 누르면 쿨타임에 딱 맞춰져요. 오버레이를 닫아 둔 중에도 보여요."
	}
	sherbet::end_card();

	if (alarm_two_col)
		ImGui::TableNextColumn();
	else
		ImGui::Spacing();

	// SHERBET: 자리비움 알리미 — 이동 키를 안 누른 채 정한 시간이 지나면 화면에 경고를 띄운다(무료).
	// 캐릭터를 대신 움직이지 않는다. 알려 주기만 한다.
	sherbet::begin_card("##set_afk");
	{
		const double afk_now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();

		// 상태 줄: "켜짐 · 가만히 9분 · 경고까지 3:12" / "켜짐 · 가만히 9분 · 경고 중" / "꺼짐 · 가만히 9분"
		char afk_st[128];
		const int afk_left = sherbet::afk::seconds_left(_sherbet_afk, afk_now, _sherbet_afk_minutes);
		if (_sherbet_afk_on && afk_left > 0)
			std::snprintf(afk_st, sizeof(afk_st), "\xEC\xBC\x9C\xEC\xA7\x90 \xC2\xB7 \xEA\xB0\x80\xEB\xA7\x8C\xED\x9E\x88 %d\xEB\xB6\x84 \xC2\xB7 \xEA\xB2\xBD\xEA\xB3\xA0\xEA\xB9\x8C\xEC\xA7\x80 %d:%02d", // "켜짐 · 가만히 N분 · 경고까지 m:ss"
				_sherbet_afk_minutes, afk_left / 60, afk_left % 60);
		else if (_sherbet_afk_on && afk_left == 0)
			std::snprintf(afk_st, sizeof(afk_st), "\xEC\xBC\x9C\xEC\xA7\x90 \xC2\xB7 \xEA\xB0\x80\xEB\xA7\x8C\xED\x9E\x88 %d\xEB\xB6\x84 \xC2\xB7 \xEA\xB2\xBD\xEA\xB3\xA0 \xEC\xA4\x91", _sherbet_afk_minutes); // "켜짐 · 가만히 N분 · 경고 중"
		else
			std::snprintf(afk_st, sizeof(afk_st), "%s \xC2\xB7 \xEA\xB0\x80\xEB\xA7\x8C\xED\x9E\x88 %d\xEB\xB6\x84", // "켜짐/꺼짐 · 가만히 N분"
				_sherbet_afk_on ? "\xEC\xBC\x9C\xEC\xA7\x90" : "\xEA\xBA\xBC\xEC\xA7\x90", _sherbet_afk_minutes);

		if (card_head(ICON_FK_HOURGLASS_HALF "  " "\xEC\x9E\x90\xEB\xA6\xAC\xEB\xB9\x84\xEC\x9B\x80 \xEC\x95\x8C\xEB\xA6\xAC\xEB\xAF\xB8", "##afk_on", &_sherbet_afk_on, afk_st, _sherbet_afk_on)) // "자리비움 알리미"
		{
			// 켜는 순간부터 센다.
			_sherbet_afk = sherbet::afk::state();
			modified = true;
		}

		ImGui::SetNextItemWidth(ImMax(90.0f, 4.0f * ImGui::GetFontSize()));
		if (ImGui::DragInt("##afkm", &_sherbet_afk_minutes, 0.1f, sherbet::afk::kMinMinutes, sherbet::afk::kMaxMinutes, "%d\xEB\xB6\x84")) // "..분"
			modified = true;
		_sherbet_afk_minutes = sherbet::afk::clamp_minutes(_sherbet_afk_minutes);

		// 테스트 — 정한 시간을 기다리지 않고 모양을 본다. 실제 경고와 같은 길(show.remaining)로 띄운다.
		ImGui::SameLine();
		if (sherbet::pill_button(ICON_FK_HOURGLASS_HALF "  " "\xED\x85\x8C\xEC\x8A\xA4\xED\x8A\xB8##afk", false)) // "테스트"
			_sherbet_afk.show.remaining = 4.0f;

		if (ImGui::Checkbox("\xEB\x82\xA8\xEC\x9D\x80 \xEC\x8B\x9C\xEA\xB0\x84\xEC\x9D\x84 \xED\x99\x94\xEB\xA9\xB4\xEC\x97\x90 \xED\x91\x9C\xEC\x8B\x9C##afk_show", &_sherbet_afk_show)) // "남은 시간을 화면에 표시"
			modified = true;
		if (_sherbet_afk_show)
			sherbet_hint("\xEB\xA9\x94\xEB\x89\xB4\xEB\xA5\xBC \xEC\x97\xB0 \xEC\xB1\x84\xEB\xA1\x9C \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\x98 \xEB\x82\xA8\xEC\x9D\x80 \xEC\x8B\x9C\xEA\xB0\x84 \xED\x91\x9C\xEC\x8B\x9C\xEB\xA5\xBC \xEB\x81\x8C\xEC\x96\xB4\xEC\x84\x9C \xEC\x9B\x90\xED\x95\x98\xEB\x8A\x94 \xEA\xB3\xB3\xEC\x9C\xBC\xEB\xA1\x9C \xEC\x98\xAE\xEA\xB8\xB8 \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94."); // "메뉴를 연 채로 화면의 남은 시간 표시를 끌어서 원하는 곳으로 옮길 수 있어요."

		sherbet_hint("\xEC\x9D\xB4\xEB\x8F\x99 \xED\x82\xA4(W\xC2\xB7" "A\xC2\xB7S\xC2\xB7" "D)\xEB\xA5\xBC \xEB\x88\x84\xEB\xA5\xB4\xEC\xA7\x80 \xEC\x95\x8A\xEC\x9D\x80 \xEC\xB1\x84 \xEC\xA0\x95\xED\x95\x9C \xEC\x8B\x9C\xEA\xB0\x84\xEC\x9D\xB4 \xEC\xA7\x80\xEB\x82\x98\xEB\xA9\xB4 \xED\x99\x94\xEB\xA9\xB4 \xEC\x9C\x84\xEC\xAA\xBD\xEC\x97\x90 \xEA\xB2\xBD\xEA\xB3\xA0\xEA\xB0\x80 \xEB\x96\xA0\xEC\x9A\x94. \xEC\x9B\x80\xEC\xA7\x81\xEC\x9D\xB4\xEB\xA9\xB4 \xEC\x82\xAC\xEB\x9D\xBC\xEC\xA7\x80\xEA\xB3\xA0 \xEC\xB2\x98\xEC\x9D\x8C\xEB\xB6\x80\xED\x84\xB0 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\x84\xB8\xEC\x9A\x94. \xEC\xB1\x84\xED\x8C\x85 \xEC\xB9\xA0 \xEB\x95\x8C\xEC\xB2\x98\xEB\x9F\xBC \xED\x86\xA1 \xEB\x88\x84\xEB\xA5\xB4\xEB\x8A\x94 \xEA\xB1\xB4 \xEC\x9B\x80\xEC\xA7\x81\xEC\x9D\xB8 \xEA\xB1\xB8\xEB\xA1\x9C \xEC\xB9\x98\xEC\xA7\x80 \xEC\x95\x8A\xEC\x95\x84\xEC\x9A\x94. \xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEB\xA5\xBC \xEB\x8B\xAB\xEC\x95\x84 \xEB\x91\x94 \xEC\xA4\x91\xEC\x97\x90\xEB\x8F\x84 \xEB\xB3\xB4\xEC\x97\xAC\xEC\x9A\x94."); // "이동 키(W·A·S·D)를 누르지 않은 채 정한 시간이 지나면 화면 위쪽에 경고가 떠요. 움직이면 사라지고 처음부터 다시 세요. 채팅 칠 때처럼 톡 누르는 건 움직인 걸로 치지 않아요. 오버레이를 닫아 둔 중에도 보여요."
	}
	sherbet::end_card();

	if (alarm_two_col)
		ImGui::EndTable();
	}

	// SHERBET: 커스텀 배경 이미지 — 오버레이 배경을 내 사진으로.
	// ⚠️ 예전엔 has_feature 로 **헤더째 숨겼다.** 그래서 안 산 사람 화면에는 이 기능이
	//    아예 존재하지 않았고, 디스코드 역할까지 만들어 둔 상품을 아무도 볼 수 없었다.
	//    (sherbet_paid.hpp 머리말: "안 보이는 기능은 한 개도 안 팔린다.")
	//    이제 헤더는 **언제나** 보이고, 안쪽이 진열대냐 진짜 UI 냐만 갈린다 —
	//    스프레이/최적화 탭이 이미 쓰던 방식과 같다.
	if (_sherbet_settings_seg == 2) // 꾸미기
	{
	if (!sherbet_feature_unlocked("custompicture"))
	{
		if (const sherbet::paid::feature *const bg_f = sherbet::paid::find("custompicture"))
			sherbet_draw_bg_lock_card(*bg_f);
		ImGui::Spacing();
	}
	else
	{
		sherbet::begin_card("##set_bg");
		bool bg_changed = false;
		char bg_st[160];
		if (!_sherbet_bg_on)
			std::snprintf(bg_st, sizeof(bg_st), "%s", "\xEA\xBA\xBC\xEC\xA7\x90"); // "꺼짐"
		else if (_sherbet_bg_file.empty())
			std::snprintf(bg_st, sizeof(bg_st), "%s", "\xEC\xBC\x9C\xEC\xA7\x90 \xC2\xB7 \xEC\x82\xAC\xEC\xA7\x84\xEC\x9D\x84 \xEA\xB3\xA8\xEB\x9D\xBC \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"); // "켜짐 · 사진을 골라 주세요"
		else
			std::snprintf(bg_st, sizeof(bg_st), "\xEC\xBC\x9C\xEC\xA7\x90 \xC2\xB7 %s", _sherbet_bg_file.c_str()); // "켜짐 · 파일명"
		if (card_head(ICON_FK_PICTURE "  " "\xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80 \xEB\xB0\xB0\xEA\xB2\xBD", "##bg_on", &_sherbet_bg_on, bg_st, _sherbet_bg_on)) // "커스텀 배경"
		{
			_sherbet_bg_dirty = true;
			bg_changed = true;
		}

		const std::filesystem::path bg_dir = _config_path.parent_path() / L"Sherbet-Backgrounds";
		static std::vector<std::string> bg_files;
		static bool bg_need_scan = true;
		if (bg_need_scan)
		{
			bg_need_scan = false;
			bg_files.clear();
			std::error_code ec;
			std::filesystem::create_directories(bg_dir, ec); // 없으면 폴더 생성
			for (std::filesystem::directory_iterator it(bg_dir, ec), end; it != end; it.increment(ec))
			{
				if (!it->is_regular_file(ec)) continue;
				std::string e = it->path().extension().u8string();
				std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (sherbet::bgview::is_image_ext(e)) // 배경 보기 [이전]/[다음] 과 같은 판정
					bg_files.push_back(it->path().filename().u8string());
			}
		}

		if (ImGui::BeginCombo("\xEC\x9D\xB4\xEB\xAF\xB8\xEC\xA7\x80 \xED\x8C\x8C\xEC\x9D\xBC##bg", _sherbet_bg_file.empty() ? "-" : _sherbet_bg_file.c_str())) // "이미지 파일"
		{
			for (const std::string &f : bg_files)
				if (ImGui::Selectable(f.c_str(), f == _sherbet_bg_file))
				{ _sherbet_bg_file = f; _sherbet_bg_dirty = true; bg_changed = true; }
			ImGui::EndCombo();
		}
		// 실패했으면 안내 대신 이유를 말한다 — 예전엔 사진을 골라도 아무 일이 안 일어나고
		// 이유가 어디에도 없었다(stb_image 는 프로그레시브 JPEG 를 못 푼다).
		if (_sherbet_bg_load == 2)
			ImGui::TextColored(sherbet::status_color(sherbet::status::bad), "%s",
				ICON_FK_CANCEL "  " "\xEC\x9D\xB4 \xEC\x82\xAC\xEC\xA7\x84\xEC\x9D\x84 \xEC\x9D\xBD\xEC\xA7\x80 \xEB\xAA\xBB\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 PNG \xEB\x82\x98 \xEC\x9D\xBC\xEB\xB0\x98 JPG \xEB\xA1\x9C \xEB\x8B\xA4\xEC\x8B\x9C \xEC\xA0\x80\xEC\x9E\xA5\xED\x95\xB4 \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94"); // "이 사진을 읽지 못했어요 — PNG 나 일반 JPG 로 다시 저장해 보세요"
		else
			ImGui::TextDisabled("%s", "\xEC\x82\xAC\xEC\xA7\x84\xEC\x9D\x84 \xED\x8F\xB4\xEB\x8D\x94\xEC\x97\x90 \xEB\x84\xA3\xEA\xB3\xA0 \xEB\xAA\xA9\xEB\xA1\x9D\xEC\x97\x90\xEC\x84\x9C \xEA\xB3\xA0\xEB\xA5\xB4\xEC\x84\xB8\xEC\x9A\x94"); // 안내
		if (_sherbet_bg_anim != nullptr)
		{
			const auto bg_anim_st = static_cast<sherbet::bganim::status>(_sherbet_bg_anim->state.load());
			if (bg_anim_st == sherbet::bganim::status::loading)
				ImGui::TextDisabled("%s", "GIF \xEB\xA5\xBC \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEB\x8A\x94 \xEC\xA4\x91\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94"); // "GIF 를 불러오는 중이에요"
			else if (bg_anim_st == sherbet::bganim::status::fallback)
				ImGui::TextDisabled("%s", "GIF \xEA\xB0\x80 \xEB\x84\x88\xEB\xAC\xB4 \xED\x81\xAC\xEA\xB1\xB0\xEB\x82\x98 \xEC\x9D\xBC\xEB\xB6\x80\xEA\xB0\x80 \xEA\xB9\xA8\xEC\xA0\xB8\xEC\x84\x9C \xEC\xB2\xAB \xEC\x9E\xA5\xEB\xA9\xB4\xEB\xA7\x8C \xEB\xB3\xB4\xEC\x97\xAC \xEC\xA4\x98\xEC\x9A\x94"); // "GIF 가 너무 크거나 일부가 깨져서 첫 장면만 보여 줘요"
		}
		ImGui::TextDisabled("%s", "GIF \xEB\x8F\x84 \xEB\x8F\xBC\xEC\x9A\x94 (\xEC\x9B\x80\xEC\xA7\x81\xEC\x9D\xB4\xEB\x8A\x94 \xEB\xB0\xB0\xEA\xB2\xBD) \xC2\xB7 \xED\x81\xB0 GIF \xEB\x8A\x94 \xEC\x9E\x90\xEB\x8F\x99\xEC\x9C\xBC\xEB\xA1\x9C \xEC\xA4\x84\xEC\x97\xAC\xEC\x9A\x94"); // "GIF 도 돼요 (움직이는 배경) · 큰 GIF 는 자동으로 줄여요"

		if (ImGui::Button("\xED\x8F\xB4\xEB\x8D\x94 \xEC\x97\xB4\xEA\xB8\xB0##bg")) // "폴더 열기"
		{
			std::error_code ec;
			std::filesystem::create_directories(bg_dir, ec);
			utils::open_explorer(bg_dir);
			bg_need_scan = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("\xEC\x83\x88\xEB\xA1\x9C\xEA\xB3\xA0\xEC\xB9\xA8##bg")) // "새로고침"
		{
			bg_need_scan = true;
			_sherbet_bg_dirty = true; // 고른 파일도 다시 읽는다(같은 GIF 라도 풀어 둔 장면을 놓고 다시 푼다)
			_sherbet_bg_reload = true;
		}

		bg_changed |= ImGui::SliderFloat("\xED\x88\xAC\xEB\xAA\x85\xEB\x8F\x84##bg", &_sherbet_bg_opacity, 0.0f, 1.0f, "%.2f"); // "투명도"
		bg_changed |= ImGui::SliderFloat("\xEC\x96\xB4\xEB\x91\xA1\xEA\xB2\x8C(\xEA\xB0\x80\xEB\x8F\x85\xEC\x84\xB1)", &_sherbet_bg_dim, 0.0f, 1.0f, "%.2f"); // "어둡게(가독성)"

		if (bg_changed)
			modified = true;
		sherbet::end_card();
	}
	}

	// SHERBET: 기본 설정 세그먼트 — 폴더 열기 + 리쉐이드 원래 설정 + 잠금 화면 미리보기(판매자 확인용).
	if (_sherbet_settings_seg == 3)
	{
	if (ImGui::Button(ICON_FK_FOLDER " " + _("Open base folder in explorer"), ImVec2(ImGui::GetContentRegionAvail().x, 0)))
		utils::open_explorer(_config_path);

	// SHERBET: [메뉴 배치 초기화] — 세부 조절 패널 높이·화면 표시 위치가 엉뚱하게 저장돼 안 보이게 된 경우(티켓 A19)
	// 기본 자리로 되돌린다. 기본값은 sherbet_layout.hpp 한 곳에 있다. 효과·프리셋·켜고 끈 설정은 건드리지 않는다.
	if (imgui::confirm_button(ICON_FK_UNDO "  \xEB\xA9\x94\xEB\x89\xB4 \xEB\xB0\xB0\xEC\xB9\x98 \xEC\xB4\x88\xEA\xB8\xB0\xED\x99\x94", ImGui::GetContentRegionAvail().x, // "메뉴 배치 초기화"
			"%s", "\xEC\x84\xB8\xEB\xB6\x80 \xEC\xA1\xB0\xEC\xA0\x88 \xED\x8C\xA8\xEB\x84\x90 \xEB\x86\x92\xEC\x9D\xB4\xEC\x99\x80 \xED\x99\x94\xEB\xA9\xB4 \xED\x91\x9C\xEC\x8B\x9C(FPS\xC2\xB7\xED\x95\x9C\xEA\xB8\x80/\xEC\x98\x81\xEB\xAC\xB8\xC2\xB7\xEB\x82\xA8\xEC\x9D\x80 \xEC\x8B\x9C\xEA\xB0\x84\xC2\xB7\xEC\x82\xAC\xEC\x9D\xB4\xEB\x93\x9C\xEA\xB3\xB5\xEC\xA7\x80\xC2\xB7\xEB\x8F\x8B\xEB\xB3\xB4\xEA\xB8\xB0) \xEC\x9C\x84\xEC\xB9\x98\xEB\xA5\xBC \xEC\xB2\x98\xEC\x9D\x8C\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x90\x98\xEB\x8F\x8C\xEB\xA6\xB4\xEA\xB9\x8C\xEC\x9A\x94?")) // "세부 조절 패널 높이와 화면 표시(FPS·한글/영문·남은 시간·사이드공지·돋보기) 위치를 처음으로 되돌릴까요?"
	{
		_variable_editor_height = sherbet::layout::kVariableListHeight;
		_sherbet_osd_x = sherbet::layout::kOsdX;
		_sherbet_osd_y = sherbet::layout::kOsdY;
		_sherbet_ime_pos[0] = sherbet::layout::kImeX;
		_sherbet_ime_pos[1] = sherbet::layout::kImeY;
		_sherbet_timer_pos[0] = sherbet::layout::kTimerX;
		_sherbet_timer_pos[1] = sherbet::layout::kTimerY;
		_sherbet_side_pos[0] = sherbet::layout::kSideX;
		_sherbet_side_pos[1] = sherbet::layout::kSideY;
		_sherbet_mag_anchor[0] = sherbet::layout::kMagX;
		_sherbet_mag_anchor[1] = sherbet::layout::kMagY;
		_sherbet_mag_active_preset = -1; // 손으로 자리를 바꾼 것과 같다 — 프리셋 표시를 푼다
		modified = true;
	}
	ImGui::SetItemTooltip("%s", "\xED\x8C\xA8\xEB\x84\x90\xEC\x9D\xB4\xEB\x82\x98 \xED\x99\x94\xEB\xA9\xB4 \xED\x91\x9C\xEC\x8B\x9C\xEA\xB0\x80 \xEC\x95\x88 \xEB\xB3\xB4\xEC\x9D\xBC \xEB\x95\x8C \xEB\x88\x84\xEB\xA5\xB4\xEC\x84\xB8\xEC\x9A\x94. \xED\x9A\xA8\xEA\xB3\xBC\xC2\xB7\xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xC2\xB7\xEC\xBC\x9C\xEA\xB3\xA0 \xEB\x81\x88 \xEC\x84\xA4\xEC\xA0\x95\xEC\x9D\x80 \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C\xEC\x98\x88\xEC\x9A\x94."); // "패널이나 화면 표시가 안 보일 때 누르세요. 효과·프리셋·켜고 끈 설정은 그대로예요."
	ImGui::Spacing();

	if (ImGui::CollapsingHeader(_("General"), ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (_input != nullptr)
		{
			std::string input_processing_mode_items = _(
				"Pass on all input\n"
				"Block input when cursor is on overlay\n"
				"Block all input when overlay is visible\n");
			std::replace(input_processing_mode_items.begin(), input_processing_mode_items.end(), '\n', '\0');
			modified |= ImGui::Combo(_("Input processing"), reinterpret_cast<int *>(&_input_processing_mode), input_processing_mode_items.c_str());

			modified |= imgui::key_input_box(_("Overlay key"), _overlay_key_data, *_input);

			modified |= imgui::key_input_box(_("Effect toggle key"), _effects_key_data, *_input);
			modified |= imgui::key_input_box(_("Effect reload key"), _reload_key_data, *_input);

			modified |= imgui::key_input_box(_("Previous preset key"), _prev_preset_key_data, *_input);
			modified |= imgui::key_input_box(_("Next preset key"), _next_preset_key_data, *_input);

			modified |= ImGui::SliderInt(_("Preset transition duration"), reinterpret_cast<int *>(&_preset_transition_duration), 0, 10 * 1000);
			ImGui::SetItemTooltip(_(
				"Make a smooth transition when switching presets, but only for floating point values.\n"
				"Recommended for multiple presets that contain the same effects, otherwise set this to zero.\n"
				"Values are in milliseconds."));

			ImGui::Spacing();
		}

		modified |= imgui::file_input_box(_("Start-up preset"), nullptr, _startup_preset_path, _file_selection_path, { L".ini", L".txt" });
		ImGui::SetItemTooltip(_("When not empty, reset the current preset to this file during reloads."));

		ImGui::Spacing();

		modified |= imgui::path_list(_("Effect search paths"), _effect_search_paths, _file_selection_path, g_reshade_base_path);
		ImGui::SetItemTooltip(_("List of directory paths to be searched for effect files (.fx).\nPaths that end in \"\\**\" are searched recursively."));
		modified |= imgui::path_list(_("Texture search paths"), _texture_search_paths, _file_selection_path, g_reshade_base_path);
		ImGui::SetItemTooltip(_("List of directory paths to be searched for image files used as source for textures.\nPaths that end in \"\\**\" are searched recursively."));

		if (ImGui::Checkbox(_("Load only enabled effects"), &_effect_load_skipping))
		{
			modified = true;

			// Force load all effects in case some where skipped after load skipping was disabled
			reload_effects(!_effect_load_skipping);
		}

		if (ImGui::Button(_("Clear effect cache"), ImVec2(ImGui::CalcItemWidth(), 0)))
			clear_effect_cache();
		ImGui::SetItemTooltip(_("Clear effect cache located in \"%s\"."), _effect_cache_path.u8string().c_str());
	}

	if (ImGui::CollapsingHeader(_("Screenshots"), ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (_input != nullptr)
		{
			modified |= imgui::key_input_box(_("Screenshot key"), _screenshot_key_data, *_input);
		}

		modified |= imgui::directory_input_box(_("Screenshot path"), _screenshot_path, _file_selection_path);

		char name[260];
		name[_screenshot_name.copy(name, sizeof(name) - 1)] = '\0';
		if (ImGui::InputText(_("Screenshot name"), name, sizeof(name), ImGuiInputTextFlags_CallbackCharFilter, &is_invalid_path_element))
		{
			modified = true;
			_screenshot_name = name;

			// Strip any leading slashes, to avoid starting at drive root, rather than the screenshot path
			_screenshot_name = trim(_screenshot_name, " \t\\");
		}

		if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
		{
			ImGui::SetTooltip(_(
				"Macros you can add that are resolved during saving:\n"
				"  %%AppName%%         Name of the application (%s)\n"
				"  %%PresetName%%      File name without extension of the current preset file (%s)\n"
				"  %%BeforeAfter%%     Term describing the moment the screenshot was taken ('Before', 'After' or 'Overlay')\n"
				"  %%Date%%            Current date in format '%s'\n"
				"  %%DateYear%%        Year component of current date\n"
				"  %%DateMonth%%       Month component of current date\n"
				"  %%DateDay%%         Day component of current date\n"
				"  %%Time%%            Current time in format '%s'\n"
				"  %%TimeHour%%        Hour component of current time\n"
				"  %%TimeMinute%%      Minute component of current time\n"
				"  %%TimeSecond%%      Second component of current time\n"
				"  %%TimeMS%%          Milliseconds fraction of current time\n"
				"  %%Count%%           Number of screenshots taken this session\n"),
				g_target_executable_path.stem().u8string().c_str(),
				_current_preset_path.stem().u8string().c_str(),
				"yyyy-MM-dd",
				"HH-mm-ss");
		}

		// HDR screenshots have no alpha channel
		if (_back_buffer_format == api::format::r16g16b16a16_float || _back_buffer_color_space == api::color_space::hdr10_pq)
		{
			int hdr_screenshot_format = _screenshot_format == 3 ? 1 : 0;
			if (ImGui::Combo(_("Screenshot format"), reinterpret_cast<int *>(&hdr_screenshot_format), "Portable Network Graphics (*.png)\0JPEG XL Lossless (*.jxl)\0"))
			{
				_screenshot_format = hdr_screenshot_format == 1 ? 3 : 1;
				modified = true;
			}
		}
		else
		{
			modified |= ImGui::Combo(_("Screenshot format"), reinterpret_cast<int *>(&_screenshot_format), "Bitmap (*.bmp)\0Portable Network Graphics (*.png)\0JPEG (*.jpeg)\0JPEG XL Lossless (*.jxl)\0");

			if (_screenshot_format == 2)
				modified |= ImGui::SliderInt(_("JPEG quality"), reinterpret_cast<int *>(&_screenshot_jpeg_quality), 1, 100, "%d", ImGuiSliderFlags_AlwaysClamp);
			else
				modified |= ImGui::Checkbox(_("Clear alpha channel"), &_screenshot_clear_alpha);
		}

		modified |= ImGui::Checkbox(_("Save current preset file"), &_screenshot_include_preset);
		modified |= ImGui::Checkbox(_("Save before and after images"), &_screenshot_save_before);
		modified |= ImGui::Checkbox(_("Save separate image with the overlay visible"), &_screenshot_save_gui);

		modified |= imgui::file_input_box(_("Screenshot sound"), "sound.wav", _screenshot_sound_path, _file_selection_path, { L".wav" });
		ImGui::SetItemTooltip(_("Audio file that is played when taking a screenshot."));

		modified |= imgui::file_input_box(_("Post-save command"), "command.bat", _screenshot_post_save_command, _file_selection_path, { L".exe", L".bat", L".cmd", L".ps1", L".py" });
		ImGui::SetItemTooltip(_(
			"Executable or script that is called after saving a screenshot.\n"
			"This can be used to perform additional processing on the image (e.g. compressing it with an image optimizer)."));

		char arguments[260];
		arguments[_screenshot_post_save_command_arguments.copy(arguments, sizeof(arguments) - 1)] = '\0';
		if (ImGui::InputText(_("Post-save command arguments"), arguments, sizeof(arguments)))
		{
			modified = true;
			_screenshot_post_save_command_arguments = arguments;
		}

		if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
		{
			const char *extension = "";
			switch (_screenshot_format)
			{
			case 0:
				extension = ".bmp";
				break;
			case 1:
				extension = ".png";
				break;
			case 2:
				extension = ".jpg";
				break;
			case 3:
				extension = ".jxl";
				break;
			}

			ImGui::SetTooltip(_(
				"Macros you can add that are resolved during command execution:\n"
				"  %%AppName%%         Name of the application (%s)\n"
				"  %%PresetName%%      File name without extension of the current preset file (%s)\n"
				"  %%BeforeAfter%%     Term describing the moment the screenshot was taken ('Before', 'After' or 'Overlay')\n"
				"  %%Date%%            Current date in format '%s'\n"
				"  %%DateYear%%        Year component of current date\n"
				"  %%DateMonth%%       Month component of current date\n"
				"  %%DateDay%%         Day component of current date\n"
				"  %%Time%%            Current time in format '%s'\n"
				"  %%TimeHour%%        Hour component of current time\n"
				"  %%TimeMinute%%      Minute component of current time\n"
				"  %%TimeSecond%%      Second component of current time\n"
				"  %%TimeMS%%          Milliseconds fraction of current time\n"
				"  %%TargetPath%%      Full path to the screenshot file (%s)\n"
				"  %%TargetDir%%       Full path to the screenshot directory (%s)\n"
				"  %%TargetFileName%%  File name of the screenshot file (%s)\n"
				"  %%TargetExt%%       File extension of the screenshot file (%s)\n"
				"  %%TargetName%%      File name without extension of the screenshot file (%s)\n"
				"  %%Count%%           Number of screenshots taken this session\n"),
				g_target_executable_path.stem().u8string().c_str(),
				_current_preset_path.stem().u8string().c_str(),
				"yyyy-MM-dd",
				"HH-mm-ss",
				(_screenshot_path / (_screenshot_name + extension)).u8string().c_str(),
				_screenshot_path.u8string().c_str(),
				(_screenshot_name + extension).c_str(),
				extension,
				_screenshot_name.c_str());
		}

		modified |= imgui::directory_input_box(_("Post-save command working directory"), _screenshot_post_save_command_working_directory, _file_selection_path);
		modified |= ImGui::Checkbox(_("Hide post-save command window"), &_screenshot_post_save_command_hide_window);
	}

	if (ImGui::CollapsingHeader(_("Overlay & Styling"), ImGuiTreeNodeFlags_DefaultOpen))
	{
#if RESHADE_LOCALIZATION
		{
			std::vector<std::string> languages = resources::get_languages();

			int lang_index = 0;
			if (const auto it = std::find(languages.begin(), languages.end(), _selected_language); it != languages.end())
				lang_index = static_cast<int>(std::distance(languages.begin(), it) + 1);

			if (ImGui::Combo(_("Language"), &lang_index,
					[](void *data, int idx) -> const char * {
						return idx == 0 ? "System Default" : (*static_cast<const std::vector<std::string> *>(data))[idx - 1].c_str();
					}, &languages, static_cast<int>(languages.size() + 1)))
			{
				modified = true;
				if (lang_index == 0)
					_selected_language.clear();
				else
					_selected_language = languages[lang_index - 1];

				// Rebuild font atlas in case language needs a special font or glyph range
				_rebuild_font_atlas = true;
			}
		}
#endif

		if (ImGui::Button(_("Restart tutorial"), ImVec2(ImGui::CalcItemWidth(), 0)))
			_tutorial_index = 0;

		modified |= ImGui::Checkbox(_("Show screenshot message"), &_show_screenshot_message);

		ImGui::BeginDisabled(_preset_transition_duration == 0);
		modified |= ImGui::Checkbox(_("Show preset transition message"), &_show_preset_transition_message);
		ImGui::EndDisabled();
		if (_preset_transition_duration == 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_ForTooltip))
			ImGui::SetTooltip(_("Preset transition duration has to be non-zero for the preset transition message to show up."));

		if (_effect_load_skipping)
			modified |= ImGui::Checkbox(_("Show \"Force load all effects\" button"), &_show_force_load_effects_button);

		modified |= ImGui::Checkbox(_("Group effect files with tabs instead of a tree"), &_variable_editor_tabs);

		#pragma region Style
		// SHERBET: 스타일은 **테마가 소유한다.** draw_gui() 가 매 프레임 오버레이를 그리기 전에
		// sherbet::apply_style() 로 style.Colors 전체와 라운딩 7종을 덮어쓰므로, 아래 컨트롤들은
		// 값을 써도 다음 프레임 시작에 되돌려진다 — 콤보를 골라도 색이 안 바뀌고, 커스텀 색상
		// 편집기도 매 프레임 테마 색으로 리셋된다. **안 먹는 컨트롤을 노출하지 않는다.**
		// ⚠️ 아래 #endif 는 「Text editor style」 리전(#pragma region Editor Style) **앞**에서 닫는다.
		//    그쪽은 _editor_palette 를 채우는 살아 있는 코드고, load_custom_style() 정의도
		//    남겨 둬야 한다(_style_index 3/4 가 에디터 팔레트에 쓰인다).
		//    테마를 고르는 곳은 「마켓」 탭이다.
#if 0
		if (ImGui::Combo(_("Global style"), &_style_index, "Dark\0Light\0Default\0Custom Simple\0Custom Advanced\0Solarized Dark\0Solarized Light\0"))
		{
			modified = true;
			load_custom_style();
		}

		if (_style_index == 3) // Custom Simple
		{
			ImVec4 *const colors = _imgui_context->Style.Colors;

			if (ImGui::BeginChild("##colors", ImVec2(0, 105), ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_AlwaysVerticalScrollbar))
			{
				ImGui::PushItemWidth(-160);
				modified_custom_style |= ImGui::ColorEdit3("Background", &colors[ImGuiCol_WindowBg].x);
				modified_custom_style |= ImGui::ColorEdit3("ItemBackground", &colors[ImGuiCol_FrameBg].x);
				modified_custom_style |= ImGui::ColorEdit3("Text", &colors[ImGuiCol_Text].x);
				modified_custom_style |= ImGui::ColorEdit3("ActiveItem", &colors[ImGuiCol_ButtonActive].x);
				ImGui::PopItemWidth();
			}
			ImGui::EndChild();

			// Change all colors using the above as base
			if (modified_custom_style)
			{
				colors[ImGuiCol_PopupBg] = colors[ImGuiCol_WindowBg]; colors[ImGuiCol_PopupBg].w = 0.92f;

				colors[ImGuiCol_ChildBg] = colors[ImGuiCol_FrameBg]; colors[ImGuiCol_ChildBg].w = 0.00f;
				colors[ImGuiCol_MenuBarBg] = colors[ImGuiCol_FrameBg]; colors[ImGuiCol_MenuBarBg].w = 0.57f;
				colors[ImGuiCol_ScrollbarBg] = colors[ImGuiCol_FrameBg]; colors[ImGuiCol_ScrollbarBg].w = 1.00f;

				colors[ImGuiCol_TextDisabled] = colors[ImGuiCol_Text]; colors[ImGuiCol_TextDisabled].w = 0.58f;
				colors[ImGuiCol_Border] = colors[ImGuiCol_Text]; colors[ImGuiCol_Border].w = 0.30f;
				colors[ImGuiCol_Separator] = colors[ImGuiCol_Text]; colors[ImGuiCol_Separator].w = 0.32f;
				colors[ImGuiCol_SeparatorHovered] = colors[ImGuiCol_Text]; colors[ImGuiCol_SeparatorHovered].w = 0.78f;
				colors[ImGuiCol_SeparatorActive] = colors[ImGuiCol_Text]; colors[ImGuiCol_SeparatorActive].w = 1.00f;
				colors[ImGuiCol_PlotLines] = colors[ImGuiCol_Text]; colors[ImGuiCol_PlotLines].w = 0.63f;
				colors[ImGuiCol_PlotHistogram] = colors[ImGuiCol_Text]; colors[ImGuiCol_PlotHistogram].w = 0.63f;

				colors[ImGuiCol_FrameBgHovered] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_FrameBgHovered].w = 0.68f;
				colors[ImGuiCol_FrameBgActive] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_FrameBgActive].w = 1.00f;
				colors[ImGuiCol_TitleBg] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_TitleBg].w = 0.45f;
				colors[ImGuiCol_TitleBgCollapsed] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_TitleBgCollapsed].w = 0.35f;
				colors[ImGuiCol_TitleBgActive] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_TitleBgActive].w = 0.58f;
				colors[ImGuiCol_ScrollbarGrab] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_ScrollbarGrab].w = 0.31f;
				colors[ImGuiCol_ScrollbarGrabHovered] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_ScrollbarGrabHovered].w = 0.78f;
				colors[ImGuiCol_ScrollbarGrabActive] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_ScrollbarGrabActive].w = 1.00f;
				colors[ImGuiCol_CheckMark] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_CheckMark].w = 0.80f;
				colors[ImGuiCol_SliderGrab] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_SliderGrab].w = 0.24f;
				colors[ImGuiCol_SliderGrabActive] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_SliderGrabActive].w = 1.00f;
				colors[ImGuiCol_Button] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_Button].w = 0.44f;
				colors[ImGuiCol_ButtonHovered] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_ButtonHovered].w = 0.86f;
				colors[ImGuiCol_Header] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_Header].w = 0.76f;
				colors[ImGuiCol_HeaderHovered] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_HeaderHovered].w = 0.86f;
				colors[ImGuiCol_HeaderActive] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_HeaderActive].w = 1.00f;
				colors[ImGuiCol_ResizeGrip] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_ResizeGrip].w = 0.20f;
				colors[ImGuiCol_ResizeGripHovered] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_ResizeGripHovered].w = 0.78f;
				colors[ImGuiCol_ResizeGripActive] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_ResizeGripActive].w = 1.00f;
				colors[ImGuiCol_PlotLinesHovered] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_PlotLinesHovered].w = 1.00f;
				colors[ImGuiCol_PlotHistogramHovered] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_PlotHistogramHovered].w = 1.00f;
				colors[ImGuiCol_TextSelectedBg] = colors[ImGuiCol_ButtonActive]; colors[ImGuiCol_TextSelectedBg].w = 0.43f;

				colors[ImGuiCol_Tab] = colors[ImGuiCol_Button];
				colors[ImGuiCol_TabSelected] = colors[ImGuiCol_ButtonActive];
				colors[ImGuiCol_TabSelectedOverline] = colors[ImGuiCol_TabSelected];
				colors[ImGuiCol_TabHovered] = colors[ImGuiCol_ButtonHovered];
				colors[ImGuiCol_TabDimmed] = ImLerp(colors[ImGuiCol_Tab], colors[ImGuiCol_TitleBg], 0.80f);
				colors[ImGuiCol_TabDimmedSelected] = ImLerp(colors[ImGuiCol_TabSelected], colors[ImGuiCol_TitleBg], 0.40f);
				colors[ImGuiCol_TabDimmedSelectedOverline] = colors[ImGuiCol_TabDimmedSelected];
				colors[ImGuiCol_DockingPreview] = colors[ImGuiCol_Header] * ImVec4(1.0f, 1.0f, 1.0f, 0.7f);
				colors[ImGuiCol_DockingEmptyBg] = ImVec4(0.20f, 0.20f, 0.20f, 1.00f);
			}
		}
		if (_style_index == 4) // Custom Advanced
		{
			if (ImGui::BeginChild("##colors", ImVec2(0, 300), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_AlwaysVerticalScrollbar))
			{
				ImGui::PushItemWidth(-160);
				for (ImGuiCol i = 0; i < ImGuiCol_COUNT; i++)
				{
					ImGui::PushID(i);
					modified_custom_style |= ImGui::ColorEdit4("##color", &_imgui_context->Style.Colors[i].x, ImGuiColorEditFlags_AlphaBar);
					ImGui::SameLine();
					ImGui::TextUnformatted(ImGui::GetStyleColorName(i));
					ImGui::PopID();
				}
				ImGui::PopItemWidth();
			}
			ImGui::EndChild();
		}
#endif // SHERBET: 위 스타일 컨트롤은 apply_style() 이 매 프레임 덮어써서 동작하지 않는다
		#pragma endregion

		#pragma region Editor Style
		if (ImGui::Combo(_("Text editor style"), &_editor_style_index, "Dark\0Light\0Custom\0Solarized Dark\0Solarized Light\0"))
		{
			modified = true;
			load_custom_style();
		}

		if (_editor_style_index == 2)
		{
			if (ImGui::BeginChild("##editor_colors", ImVec2(0, 300), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_AlwaysVerticalScrollbar))
			{
				ImGui::PushItemWidth(-160);
				for (ImGuiCol i = 0; i < imgui::code_editor::color_palette_max; i++)
				{
					ImVec4 color = ImGui::ColorConvertU32ToFloat4(_editor_palette[i]);
					ImGui::PushID(i);
					modified_custom_style |= ImGui::ColorEdit4("##editor_color", &color.x, ImGuiColorEditFlags_AlphaBar);
					ImGui::SameLine();
					ImGui::TextUnformatted(imgui::code_editor::get_palette_color_name(i));
					ImGui::PopID();
					_editor_palette[i] = ImGui::ColorConvertFloat4ToU32(color);
				}
				ImGui::PopItemWidth();
			}
			ImGui::EndChild();
		}
		#pragma endregion

		if (imgui::font_input_box(_("Global font"), _default_font_path.empty() ? "ProggyClean.ttf" : _default_font_path.u8string().c_str(), _font_path, _file_selection_path, _font_size))
		{
			modified = true;
			_rebuild_font_atlas = true;
		}

		if (_imgui_context->IO.Fonts->Fonts[0]->Sources.Size > (_font_path.empty() ? 2 : 3) && // Latin font + main font + icon font (+ SHERBET 한글 채움 Jua — 글꼴을 고른 경우)
			imgui::font_input_box(_("Latin font"), "ProggyClean.ttf", _latin_font_path, _file_selection_path, _font_size))
		{
			modified = true;
			_rebuild_font_atlas = true;
		}

		if (imgui::font_input_box(_("Text editor font"), _default_editor_font_path.empty() ? "ProggyClean.ttf" : _default_editor_font_path.u8string().c_str(), _editor_font_path, _file_selection_path, _editor_font_size))
		{
			modified = true;
			_rebuild_font_atlas = true;
		}

		if (float &alpha = _imgui_context->Style.Alpha; ImGui::SliderFloat(_("Global alpha"), &alpha, 0.1f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
		{
			// Prevent user from setting alpha to zero
			alpha = std::max(alpha, 0.1f);
			modified = true;
		}

		// Only show on possible HDR swap chains
		if (_back_buffer_format == api::format::r16g16b16a16_float || _back_buffer_color_space == api::color_space::hdr10_pq)
		{
			if (ImGui::SliderFloat(_("HDR overlay brightness"), &_hdr_overlay_brightness, 20.f, 400.f, "%.0f nits", ImGuiSliderFlags_AlwaysClamp))
				modified = true;

			if (ImGui::Combo(_("Overlay color space"), reinterpret_cast<int *>(&_hdr_overlay_overwrite_color_space), "Auto\0SDR\0scRGB\0HDR10\0HLG\0"))
				modified = true;
		}

		// SHERBET: 「Frame rounding」 슬라이더 제거. apply_style() 이 매 프레임 style.FrameRounding
		// 을 10 으로 되돌려 놓기 때문에, 손잡이를 끌면 그 자리에서 즉시 되튀었다(값이 저장조차
		// 되지 않는다). 라운딩은 테마가 정한다. 위 「Global style」 리전과 같은 이유다.
#if 0
		if (float &rounding = _imgui_context->Style.FrameRounding; ImGui::SliderFloat(_("Frame rounding"), &rounding, 0.0f, 12.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp))
		{
			// Apply the same rounding to everything
			_imgui_context->Style.WindowRounding = rounding;
			_imgui_context->Style.ChildRounding = rounding;
			_imgui_context->Style.PopupRounding = rounding;
			_imgui_context->Style.ScrollbarRounding = rounding;
			_imgui_context->Style.GrabRounding = rounding;
			_imgui_context->Style.TabRounding = rounding;
			modified = true;
		}
#endif

		if (!_is_vr)
		{
			ImGui::Spacing();

			// SHERBET: OSD 표시를 켬/끔 2단계로 단순화(예전 3단계 tristate 제거 — 손님 혼동 방지)
			auto osd_toggle = [&](const char *label, unsigned int &v) {
				bool on = v != 0;
				if (ImGui::Checkbox(label, &on)) { v = on ? 1u : 0u; modified = true; }
			};
			ImGui::BeginGroup();
			osd_toggle(_("Show clock"), _show_clock);
			ImGui::SameLine(0, 10);
			osd_toggle(_("Show FPS"), _show_fps);
			ImGui::SameLine(0, 10);
			osd_toggle(_("Show frame time"), _show_frametime);
			osd_toggle(_("Show preset name"), _show_preset_name);
			ImGui::EndGroup();
			ImGui::SetItemTooltip(_("Check to always show on screen."));
			// SHERBET: "화면 구석 FPS 숫자 어떻게 꺼요" 문의(티켓 사용법·화면 표시). 끄는 곳이 바로 위라는 것만 한 줄로.
			ImGui::TextDisabled("%s", "\xEA\xB2\x8C\xEC\x9E\x84 \xED\x99\x94\xEB\xA9\xB4\xEC\x9D\x98 FPS \xEC\x88\xAB\xEC\x9E\x90\xEB\x8A\x94 \xEC\x9C\x84 'FPS \xED\x91\x9C\xEC\x8B\x9C' \xEC\xB2\xB4\xED\x81\xAC\xEB\xA5\xBC \xEB\x81\x84\xEB\xA9\xB4 \xEC\x82\xAC\xEB\x9D\xBC\xEC\xA0\xB8\xEC\x9A\x94"); // "게임 화면의 FPS 숫자는 위 'FPS 표시' 체크를 끄면 사라져요"

			if (_input != nullptr)
			{
				modified |= imgui::key_input_box(_("FPS key"), _fps_key_data, *_input);
				modified |= imgui::key_input_box(_("Frame time key"), _frametime_key_data, *_input);
			}

			if (_show_clock)
				modified |= ImGui::Combo(_("Clock format"), reinterpret_cast<int *>(&_clock_format), "HH:mm\0HH:mm:ss\0yyyy-MM-dd HH:mm:ss\0");

			modified |= ImGui::SliderFloat(_("OSD text size"), &_fps_scale, 0.2f, 2.5f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
			modified |= ImGui::ColorEdit4(_("OSD text color"), _fps_col, ImGuiColorEditFlags_AlphaBar);

			modified |= ImGui::SliderFloat("OSD X", &_sherbet_osd_x, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			modified |= ImGui::SliderFloat("OSD Y", &_sherbet_osd_y, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
			modified |= ImGui::Checkbox("OSD \xEA\xB0\x80\xEB\xA1\x9C\xEB\xA1\x9C \xEB\xB0\xB0\xEC\xB9\x98", &_sherbet_osd_horizontal); // "OSD 가로로 배치"
			ImGui::SetItemTooltip("\xEC\x8B\x9C\xEA\xB3\x84\xC2\xB7" "FPS" "\xC2\xB7\xED\x94\x84\xEB\xA0\x88\xEC\x9E\x84\xED\x83\x80\xEC\x9E\x84\xC2\xB7\xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEB\xAA\x85\xEC\x9D\x84 \xEC\x84\xB8\xEB\xA1\x9C\xEA\xB0\x80 \xEC\x95\x84\xEB\x8B\x8C \xEA\xB0\x80\xEB\xA1\x9C \xED\x95\x9C \xEC\xA4\x84\xEB\xA1\x9C \xED\x91\x9C\xEC\x8B\x9C"); // 시계·FPS·프레임타임·프리셋명을 세로가 아닌 가로 한 줄로 표시
		}
	}


	// SHERBET: 잠금 화면 미리보기 — 유료 기능이 잠겼을 때의 판매 화면을 눈으로 확인하는 스위치.
	// ⚠️ 이게 없으면 판매자는 **제일 중요한 화면을 한 번도 볼 수 없다.** sherbet::has_feature()
	//    는 auth 가 꺼진 개발/데모 빌드에서 무조건 true 이고, 온라인 인증 빌드라도 판매자
	//    본인은 역할을 전부 갖고 있어 언제나 열린 화면만 보게 된다.
	// 켜면 유료 기능은 권한과 무관하게 잠긴 것으로 취급되고(판매 카드 표시 + 기록/측정 정지),
	// 끄면 즉시 원래대로 돌아온다. 구매 내역과는 아무 관계가 없다.
	ImGui::Spacing();
	sherbet::begin_card("##set_lockpreview");
	{
		if (card_head(ICON_FK_LOCK "  " "\xEC\x9E\xA0\xEA\xB8\x88 \xED\x99\x94\xEB\xA9\xB4 \xEB\xAF\xB8\xEB\xA6\xAC\xEB\xB3\xB4\xEA\xB8\xB0", "##lockpreview_on", &_sherbet_lock_preview, // "잠금 화면 미리보기"
				_sherbet_lock_preview ? "\xEC\xBC\x9C\xEC\xA7\x90" : "\xEA\xBA\xBC\xEC\xA7\x90 \xC2\xB7 \xED\x8C\x90\xEB\xA7\xA4\xEC\x9E\x90 \xED\x99\x95\xEC\x9D\xB8\xEC\x9A\xA9", _sherbet_lock_preview)) // "켜짐" / "꺼짐 · 판매자 확인용"
			modified = true;
		sherbet_hint("\xEC\x9C\xA0\xEB\xA3\x8C \xEA\xB8\xB0\xEB\x8A\xA5\xEC\x9D\xB4 \xEC\x9E\xA0\xEA\xB2\xA8 \xEC\x9E\x88\xEC\x9D\x84 \xEB\x95\x8C \xEC\x96\xB4\xEB\x96\xBB\xEA\xB2\x8C \xEB\xB3\xB4\xEC\x9D\xB4\xEB\x8A\x94\xEC\xA7\x80 \xED\x99\x95\xEC\x9D\xB8\xED\x95\x98\xEB\x8A\x94 \xEC\x8A\xA4\xEC\x9C\x84\xEC\xB9\x98\xEC\x98\x88\xEC\x9A\x94. \xEC\xBC\x9C\xEB\x8F\x84 \xEA\xB5\xAC\xEB\xA7\xA4 \xEB\x82\xB4\xEC\x97\xAD\xEC\x97\x90\xEB\x8A\x94 \xEC\x98\x81\xED\x96\xA5\xEC\x9D\xB4 \xEC\x97\x86\xEA\xB3\xA0, \xEB\x81\x84\xEB\xA9\xB4 \xEB\xB0\x94\xEB\xA1\x9C \xEC\x9B\x90\xEB\x9E\x98\xEB\x8C\x80\xEB\xA1\x9C \xEB\x8F\x8C\xEC\x95\x84\xEC\x98\xB5\xEB\x8B\x88\xEB\x8B\xA4."); // "유료 기능이 잠겨 있을 때 어떻게 보이는지 확인하는 스위치예요. 켜도 구매 내역에는 영향이 없고, 끄면 바로 원래대로 돌아옵니다."
		if (_sherbet_lock_preview)
			ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s", ICON_FK_WARNING "  \xEC\xA7\x80\xEA\xB8\x88 \xEC\x9E\xA0\xEA\xB8\x88 \xED\x99\x94\xEB\xA9\xB4 \xEB\xAF\xB8\xEB\xA6\xAC\xEB\xB3\xB4\xEA\xB8\xB0\xEA\xB0\x80 \xEC\xBC\x9C\xEC\xA0\xB8 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\x9C\xA0\xEB\xA3\x8C \xEA\xB8\xB0\xEB\x8A\xA5\xEC\x9D\xB4 \xEC\x9E\xA0\xEA\xB8\xB4 \xEA\xB2\x83\xEC\xB2\x98\xEB\x9F\xBC \xEB\xB3\xB4\xEC\x9D\xB4\xEA\xB3\xA0 \xEC\x8B\xA4\xEC\xA0\x9C\xEB\xA1\x9C \xEB\x8F\x99\xEC\x9E\x91\xED\x95\x98\xEC\xA7\x80 \xEC\x95\x8A\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4."); // "지금 잠금 화면 미리보기가 켜져 있어요 — 유료 기능이 잠긴 것처럼 보이고 실제로 동작하지 않습니다."
	}
	sherbet::end_card();
	}

	if (modified)
		save_config();
	if (modified_custom_style)
		save_custom_style();
}
void reshade::runtime::draw_gui_statistics()
{
	unsigned int gpu_digits = 1;
	unsigned int cpu_digits = 1;
	uint64_t post_processing_time_cpu = 0;
	uint64_t post_processing_time_gpu = 0;

	if (!is_loading() && _effects_enabled)
	{
		for (const technique &tech : _techniques)
		{
			cpu_digits = std::max(cpu_digits, tech.average_cpu_duration >= 100'000'000 ? 3u : tech.average_cpu_duration >= 10'000'000 ? 2u : 1u);
			post_processing_time_cpu += tech.average_cpu_duration;
			gpu_digits = std::max(gpu_digits, tech.average_gpu_duration >= 100'000'000 ? 3u : tech.average_gpu_duration >= 10'000'000 ? 2u : 1u);
			post_processing_time_gpu += tech.average_gpu_duration;
		}
	}

	if (ImGui::CollapsingHeader(_("General"), ImGuiTreeNodeFlags_DefaultOpen))
	{
		_gather_gpu_statistics = true;

		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
		ImGui::PlotLines("##framerate",
			_imgui_context->FramerateSecPerFrame, static_cast<int>(std::size(_imgui_context->FramerateSecPerFrame)),
			_imgui_context->FramerateSecPerFrameIdx,
			nullptr,
			_imgui_context->FramerateSecPerFrameAccum / static_cast<int>(std::size(_imgui_context->FramerateSecPerFrame)) * 0.5f,
			_imgui_context->FramerateSecPerFrameAccum / static_cast<int>(std::size(_imgui_context->FramerateSecPerFrame)) * 1.5f,
			ImVec2(0, 50));

		const std::time_t t = std::chrono::system_clock::to_time_t(_current_time);
		struct tm tm; localtime_s(&tm, &t);

		ImGui::BeginGroup();

		ImGui::TextUnformatted(_("API:"));
		ImGui::TextUnformatted(_("Hardware:"));
		ImGui::TextUnformatted(_("Application:"));
		ImGui::TextUnformatted(_("Time:"));
		ImGui::TextUnformatted(_("Resolution:"));
		ImGui::Text(_("Frame %llu:"), _frame_count + 1);
		ImGui::TextUnformatted(_("Post-Processing:"));

		ImGui::EndGroup();
		ImGui::SameLine(ImGui::GetWindowWidth() * 0.33333333f);
		ImGui::BeginGroup();

		const char *api_name = "Unknown";
		switch (_device->get_api())
		{
		case api::device_api::d3d9:
			api_name = "D3D9";
			break;
		case api::device_api::d3d10:
			api_name = "D3D10";
			break;
		case api::device_api::d3d11:
			api_name = "D3D11";
			break;
		case api::device_api::d3d12:
			api_name = "D3D12";
			break;
		case api::device_api::opengl:
			api_name = "OpenGL";
			break;
		case api::device_api::vulkan:
			api_name = "Vulkan";
			break;
		}

		ImGui::TextUnformatted(api_name);
		if (_vendor_id != 0)
			ImGui::Text("VEN_%X", _vendor_id);
		else
			ImGui::TextUnformatted("Unknown");
		ImGui::TextUnformatted(g_target_executable_path.filename().u8string().c_str());
		ImGui::Text("%.4d-%.2d-%.2d %d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec);
		ImGui::Text("%ux%u", _effect_permutations[0].width, _effect_permutations[0].height);
		ImGui::Text("%.2f fps", _imgui_context->IO.Framerate);
		ImGui::Text("%*.3f ms CPU", cpu_digits + 4, post_processing_time_cpu * 1e-6f);

		ImGui::EndGroup();
		ImGui::SameLine(ImGui::GetWindowWidth() * 0.66666666f);
		ImGui::BeginGroup();

		ImGui::Text("0x%X", _renderer_id);
		if (_device_id != 0)
			ImGui::Text("DEV_%X", _device_id);
		else
			ImGui::TextUnformatted("Unknown");
		ImGui::Text("0x%X", static_cast<unsigned int>(std::hash<std::string>()(g_target_executable_path.stem().u8string()) & 0xFFFFFFFF));
		ImGui::Text("%.0f ms", std::chrono::duration_cast<std::chrono::nanoseconds>(_last_present_time - _start_time).count() * 1e-6f);
		ImGui::Text("Format %u (%u bpc)", static_cast<unsigned int>(_effect_permutations[0].color_format), api::format_bit_depth(_effect_permutations[0].color_format));
		ImGui::Text("%*.3f ms", gpu_digits + 4, _last_frame_duration.count() * 1e-6f);
		if (_gather_gpu_statistics && post_processing_time_gpu != 0)
			ImGui::Text("%*.3f ms GPU", gpu_digits + 4, (post_processing_time_gpu * 1e-6f));

		ImGui::EndGroup();
	}

	if (ImGui::CollapsingHeader(_("Techniques"), ImGuiTreeNodeFlags_DefaultOpen) && !is_loading() && _effects_enabled)
	{
		// Only need to gather GPU statistics if the statistics are actually visible
		_gather_gpu_statistics = true;

		ImGui::BeginGroup();

		size_t total_pass_count = 0;
		for (const technique &tech : _techniques)
			total_pass_count += tech.permutations[0].passes.size();
		std::vector<bool> long_technique_name(_techniques.size() + total_pass_count);

		total_pass_count = _techniques.size();

		for (size_t technique_index : _technique_sorting)
		{
			const reshade::technique &tech = _techniques[technique_index];

			if (!tech.enabled)
				continue;

			if (tech.permutations[0].passes.size() > 1)
				ImGui::Text("%s (%zu passes)", tech.name.c_str(), tech.permutations[0].passes.size());
			else
				ImGui::TextUnformatted(tech.name.c_str(), tech.name.c_str() + tech.name.size());

			long_technique_name[technique_index] = (ImGui::GetItemRectSize().x + 10.0f) > (ImGui::GetWindowWidth() * 0.33333333f);
			if (long_technique_name[technique_index])
				ImGui::NewLine();

			for (size_t pass_index = 0; pass_index < tech.permutations[0].passes.size(); ++pass_index, ++total_pass_count)
			{
				const reshade::technique::pass &pass = tech.permutations[0].passes[pass_index];

				if (pass.name.empty())
					ImGui::Text("  pass %-2zu", pass_index);
				else
					ImGui::Text("  pass %-2zu %s", pass_index, pass.name.c_str());

				long_technique_name[total_pass_count] = (ImGui::GetItemRectSize().x + 10.0f) > (ImGui::GetWindowWidth() * 0.66666666f);
				if (long_technique_name[total_pass_count])
					ImGui::NewLine();
			}
		}

		ImGui::EndGroup();
		ImGui::SameLine(ImGui::GetWindowWidth() * 0.33333333f);
		ImGui::BeginGroup();

		total_pass_count = _techniques.size();

		for (size_t technique_index : _technique_sorting)
		{
			const reshade::technique &tech = _techniques[technique_index];

			if (!tech.enabled)
				continue;

			if (long_technique_name[technique_index])
				ImGui::NewLine();

			if (tech.average_cpu_duration != 0)
				ImGui::Text("%*.3f ms CPU", cpu_digits + 4, tech.average_cpu_duration * 1e-6f);
			else
				ImGui::NewLine();

			for (size_t pass_index = 0; pass_index < tech.permutations[0].passes.size(); ++pass_index, ++total_pass_count)
			{
				ImGui::NewLine();

				if (long_technique_name[total_pass_count])
					ImGui::NewLine();
			}
		}

		ImGui::EndGroup();
		ImGui::SameLine(ImGui::GetWindowWidth() * 0.66666666f);
		ImGui::BeginGroup();

		total_pass_count = _techniques.size();

		for (size_t technique_index : _technique_sorting)
		{
			const reshade::technique &tech = _techniques[technique_index];

			if (!tech.enabled)
				continue;

			if (long_technique_name[technique_index])
				ImGui::NewLine();

			// GPU timings are not available for all APIs
			if (_gather_gpu_statistics && tech.average_gpu_duration != 0)
				ImGui::Text("%*.3f ms GPU", gpu_digits + 4, tech.average_gpu_duration * 1e-6f);
			else
				ImGui::NewLine();

			for (size_t pass_index = 0; pass_index < tech.permutations[0].passes.size(); ++pass_index, ++total_pass_count)
			{
				const reshade::technique::pass &pass = tech.permutations[0].passes[pass_index];

				if (long_technique_name[total_pass_count])
					ImGui::NewLine();

				if (_gather_gpu_statistics && pass.average_gpu_duration != 0)
					ImGui::Text("%*.3f ms GPU", gpu_digits + 4, pass.average_gpu_duration * 1e-6f);
				else
					ImGui::NewLine();
			}
		}

		ImGui::EndGroup();
	}

	if (ImGui::CollapsingHeader(_("Render Targets & Textures"), ImGuiTreeNodeFlags_DefaultOpen) && !is_loading())
	{
		struct texture_format_info
		{
			explicit texture_format_info(reshadefx::texture_format format)
			{
				switch (format)
				{
				default:
					assert(false);
					[[fallthrough]];
				case reshadefx::texture_format::unknown:
					name = "unknown";
					bytes_per_pixel = 0;
					components = 0;
					break;
				case reshadefx::texture_format::r8:
					name = "R8";
					bytes_per_pixel = 1;
					components = 1;
					break;
				case reshadefx::texture_format::r16f:
					name = "R16F";
					bytes_per_pixel = 2;
					components = 1;
					break;
				case reshadefx::texture_format::r16:
					name = "R16";
					bytes_per_pixel = 2;
					components = 1;
					break;
				case reshadefx::texture_format::r32f:
					name = "R32F";
					bytes_per_pixel = 4;
					components = 1;
					break;
				case reshadefx::texture_format::r32u:
					name = "R32U";
					bytes_per_pixel = 4;
					components = 1;
					break;
				case reshadefx::texture_format::r32i:
					name = "R32I";
					bytes_per_pixel = 4;
					components = 1;
					break;
				case reshadefx::texture_format::rg8:
					name = "RG8";
					bytes_per_pixel = 2;
					components = 2;
					break;
				case reshadefx::texture_format::rg16f:
					name = "RG16F";
					bytes_per_pixel = 4;
					components = 2;
					break;
				case reshadefx::texture_format::rg16:
					name = "RG16";
					bytes_per_pixel = 4;
					components = 2;
					break;
				case reshadefx::texture_format::rg32f:
					name = "RG32F";
					bytes_per_pixel = 8;
					components = 2;
					break;
				case reshadefx::texture_format::rgba8:
					name = "RGBA8";
					bytes_per_pixel = 4;
					components = 4;
					break;
				case reshadefx::texture_format::rgba16f:
					name = "RGBA16F";
					bytes_per_pixel = 8;
					components = 4;
					break;
				case reshadefx::texture_format::rgba16:
					name = "RGBA16";
					bytes_per_pixel = 8;
					components = 4;
					break;
				case reshadefx::texture_format::rgba32f:
					name = "RGBA32F";
					bytes_per_pixel = 16;
					components = 4;
					break;
				case reshadefx::texture_format::rgba32u:
					name = "RGBA32U";
					bytes_per_pixel = 16;
					components = 4;
					break;
				case reshadefx::texture_format::rgba32i:
					name = "RGBA32I";
					bytes_per_pixel = 16;
					components = 4;
					break;
				case reshadefx::texture_format::rgb10a2:
					name = "RGB10A2";
					bytes_per_pixel = 4;
					components = 4;
					break;
				case reshadefx::texture_format::rg11b10f:
					name = "RG11B10F";
					bytes_per_pixel = 4;
					components = 3;
					break;
				}
			}

			const char *name;
			int bytes_per_pixel;
			int components;
		};

		const float total_width = ImGui::GetContentRegionAvail().x;
		int texture_count = 0;
		const unsigned int num_columns = std::max(1u, static_cast<unsigned int>(std::ceil(total_width / (55.0f * ImGui::GetFontSize()))));
		const float single_image_width = (total_width / num_columns) - 5.0f;

		// Variables used to calculate memory size of textures
		size_t post_processing_memory_size = 0;
		const float memory_size_unit = 1024 * 1024;

		for (size_t texture_index = 0; texture_index < _textures.size(); ++texture_index)
		{
			const texture &tex = _textures[texture_index];

			if (tex.resource == 0 || !tex.semantic.empty() ||
				!std::any_of(tex.shared.cbegin(), tex.shared.cend(),
					[this](size_t effect_index) { return _effects[effect_index].rendering; }))
				continue;

			const texture_format_info format_info(tex.format);

			ImGui::PushID(texture_count);
			ImGui::BeginGroup();

			size_t memory_size = 0;

			for (uint32_t level = 0, width = tex.width, height = tex.height, depth = tex.depth; level < tex.levels; ++level, width /= 2, height /= 2, depth /= 2)
				memory_size += static_cast<size_t>(width) * static_cast<size_t>(height) * static_cast<size_t>(depth) * texture_format_info(tex.format).bytes_per_pixel;

			post_processing_memory_size += memory_size;

			ImGui::TextColored(ImVec4(1, 1, 1, 1), "%s%s", tex.unique_name.c_str(), tex.shared.size() > 1 ? " (pooled)" : "");
			switch (tex.type)
			{
			case reshadefx::texture_type::texture_1d:
				ImGui::Text("%u | %u mipmap(s) | %s | %.3f MiB",
					tex.width,
					tex.levels - 1,
					format_info.name,
					memory_size / memory_size_unit);
				break;
			case reshadefx::texture_type::texture_2d:
				ImGui::Text("%ux%u | %u mipmap(s) | %s | %.3f MiB",
					tex.width,
					tex.height,
					tex.levels - 1,
					format_info.name,
					memory_size / memory_size_unit);
				break;
			case reshadefx::texture_type::texture_3d:
				ImGui::Text("%ux%ux%u | %u mipmap(s) | %s | %.3f MiB",
					tex.width,
					tex.height,
					tex.depth,
					tex.levels - 1,
					format_info.name,
					memory_size / memory_size_unit);
				break;
			}

			size_t num_referenced_passes = 0;
			std::vector<std::pair<size_t, std::vector<std::string>>> references;
			for (const technique &tech : _techniques)
			{
				if (std::find(tex.shared.cbegin(), tex.shared.cend(), tech.effect_index) == tex.shared.cend())
					continue;

				std::pair<size_t, std::vector<std::string>> &reference = references.emplace_back();
				reference.first = tech.effect_index;

				for (size_t pass_index = 0; pass_index < tech.permutations[0].passes.size(); ++pass_index)
				{
					std::string pass_name = tech.permutations[0].passes[pass_index].name;
					if (pass_name.empty())
						pass_name = "pass " + std::to_string(pass_index);
					pass_name = tech.name + ' ' + pass_name;

					bool referenced = false;
					for (const reshadefx::texture_binding &binding : tech.permutations[0].passes[pass_index].texture_bindings)
					{
						if (_effects[tech.effect_index].permutations[0].module.samplers[binding.index].texture_name == tex.unique_name)
						{
							referenced = true;
							reference.second.emplace_back(pass_name + " (sampler)");
							break;
						}
					}

					for (const reshadefx::storage_binding &binding : tech.permutations[0].passes[pass_index].storage_bindings)
					{
						if (_effects[tech.effect_index].permutations[0].module.storages[binding.index].texture_name == tex.unique_name)
						{
							referenced = true;
							reference.second.emplace_back(pass_name + " (storage)");
							break;
						}
					}

					for (const std::string &render_target : tech.permutations[0].passes[pass_index].render_target_names)
					{
						if (render_target == tex.unique_name)
						{
							referenced = true;
							reference.second.emplace_back(pass_name + " (render target)");
							break;
						}
					}

					if (referenced)
						num_referenced_passes++;
				}
			}

			const bool supports_saving = (tex.type != reshadefx::texture_type::texture_3d) && (
				tex.format == reshadefx::texture_format::r8 ||
				tex.format == reshadefx::texture_format::rg8 ||
				tex.format == reshadefx::texture_format::rgba8 ||
				tex.format == reshadefx::texture_format::rgb10a2);

			const float button_size = ImGui::GetFrameHeight();
			const float button_spacing = _imgui_context->Style.ItemInnerSpacing.x;
			ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
			if (const std::string label = "Referenced by " + std::to_string(num_referenced_passes) + " pass(es) in " + std::to_string(tex.shared.size()) + " effect(s) ...";
				ImGui::ButtonEx(label.c_str(), ImVec2(single_image_width - (supports_saving ? button_spacing + button_size : 0), 0)))
				ImGui::OpenPopup("##references");
			if (supports_saving)
			{
				ImGui::SameLine(0, button_spacing);
				if (ImGui::Button(ICON_FK_FLOPPY, ImVec2(button_size, 0)))
					save_texture(tex);
				ImGui::SetItemTooltip(_("Save %s"), tex.unique_name.c_str());
			}
			ImGui::PopStyleVar();

			if (!references.empty() && ImGui::BeginPopup("##references"))
			{
				bool is_open = false;
				size_t effect_index = std::numeric_limits<size_t>::max();

				for (const std::pair<size_t, std::vector<std::string>> &reference : references)
				{
					if (reference.first != effect_index)
					{
						effect_index = reference.first;
						is_open = ImGui::TreeNodeEx(_effects[effect_index].source_file.filename().u8string().c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_NoTreePushOnOpen);
					}

					if (is_open)
					{
						for (const std::string &pass : reference.second)
						{
							ImGui::Dummy(ImVec2(_imgui_context->Style.IndentSpacing, 0.0f));
							ImGui::SameLine(0.0f, 0.0f);
							ImGui::TextUnformatted(pass.c_str(), pass.c_str() + pass.size());
						}
					}
				}

				ImGui::EndPopup();
			}

			if (tex.type == reshadefx::texture_type::texture_2d)
			{
				if (bool check = _preview_texture == texture_index && _preview_size[0] == 0; ImGui::RadioButton(_("Preview scaled"), check))
				{
					_preview_size[0] = 0;
					_preview_size[1] = 0;
					_preview_texture = !check ? texture_index : std::numeric_limits<size_t>::max();
				}
				ImGui::SameLine();
				if (bool check = _preview_texture == texture_index && _preview_size[0] != 0; ImGui::RadioButton(_("Preview original"), check))
				{
					_preview_size[0] = tex.width;
					_preview_size[1] = tex.height;
					_preview_texture = !check ? texture_index : std::numeric_limits<size_t>::max();
				}

				bool r = (_preview_size[2] & 0x000000FF) != 0;
				bool g = (_preview_size[2] & 0x0000FF00) != 0;
				bool b = (_preview_size[2] & 0x00FF0000) != 0;
				ImGui::SameLine();
				ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(_imgui_context->Style.FramePadding.x, 0));
				ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1, 0, 0, 1));
				imgui::toggle_button("R", r, 0.0f, ImGuiButtonFlags_AlignTextBaseLine);
				ImGui::PopStyleColor();
				if (format_info.components >= 2)
				{
					ImGui::SameLine(0, 1);
					ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0, 1, 0, 1));
					imgui::toggle_button("G", g, 0.0f, ImGuiButtonFlags_AlignTextBaseLine);
					ImGui::PopStyleColor();
					if (format_info.components >= 3)
					{
						ImGui::SameLine(0, 1);
						ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0, 0, 1, 1));
						imgui::toggle_button("B", b, 0.0f, ImGuiButtonFlags_AlignTextBaseLine);
						ImGui::PopStyleColor();
					}
				}
				ImGui::PopStyleVar();
				_preview_size[2] = (r ? 0x000000FF : 0) | (g ? 0x0000FF00 : 0) | (b ? 0x00FF0000 : 0) | 0xFF000000;

				const float aspect_ratio = static_cast<float>(tex.width) / static_cast<float>(tex.height);
				imgui::image_with_checkerboard_background(tex.srv[0].handle, ImVec2(single_image_width, single_image_width / aspect_ratio), _preview_size[2]);
			}

			ImGui::EndGroup();
			ImGui::PopID();

			if ((texture_count++ % num_columns) != (num_columns - 1))
				ImGui::SameLine(0.0f, 5.0f);
			else
				ImGui::Spacing();
		}

		if ((texture_count % num_columns) != 0)
			ImGui::NewLine(); // Reset ImGui::SameLine() so the following starts on a new line

		ImGui::Separator();

		ImGui::Text(_("Total memory usage: %.3f MiB"), post_processing_memory_size / memory_size_unit);
	}
}
void reshade::runtime::draw_gui_log()
{
	std::error_code ec;
	std::filesystem::path log_path = global_config().path();
	log_path.replace_extension(L".log");

	const bool filter_changed = imgui::search_input_box(_log_filter, sizeof(_log_filter), -(ImGui::GetFrameHeight() + 8.0f * ImGui::GetFontSize() + 2 * _imgui_context->Style.ItemSpacing.x));

	ImGui::SameLine();

	if (ImGui::Button(ICON_FK_FOLDER, ImVec2(ImGui::GetFrameHeight(), 0.0f)))
		utils::open_explorer(log_path);
	ImGui::SetItemTooltip(_("Open folder in explorer"));

	ImGui::SameLine();

	if (ImGui::Button(_("Clear Log"), ImVec2(8.0f * ImGui::GetFontSize(), 0.0f)))
		// Close and open the stream again, which will clear the file too
		log::open_log_file(log_path, ec);

	ImGui::Spacing();

	const uintmax_t file_size = std::filesystem::file_size(log_path, ec);
	// Defer log reloading during user interface interactions to avoid interfering with tab switching
	if (filter_changed || (_last_log_size != file_size && !ImGui::IsAnyItemActive() && !ImGui::IsAnyItemFocused() && !_log_editor.has_selection()))
	{
		_log_editor.set_readonly(true);

		if (FILE *const file = _wfsopen(log_path.c_str(), L"r", SH_DENYNO))
		{
			if (filter_changed || file_size <= _last_log_size)
				_log_editor.clear_text();
			else
				fseek(file, static_cast<long>(_last_log_size), SEEK_SET);

			char line_data[2048];
			while (fgets(line_data, sizeof(line_data), file))
			{
				const std::string_view line(line_data);
				if (string_contains(line, _log_filter))
				{
					if (line.back() != '\n')
						continue;

					const imgui::code_editor::text_pos line_pos_beg = _log_editor.get_text_end();
					_log_editor.append_text(line);
					const imgui::code_editor::text_pos line_pos_end = _log_editor.get_text_end();

					imgui::code_editor::color col = imgui::code_editor::color_default;
					/**/ if (line.find("ERROR |") != std::string_view::npos)
						col = imgui::code_editor::color_error_marker;
					else if (line.find("WARN  |") != std::string_view::npos)
						col = imgui::code_editor::color_warning_marker;
					else if (line.find("DEBUG |") != std::string_view::npos)
						col = imgui::code_editor::color_comment;
					else if (line.find("error") != std::string_view::npos)
						col = imgui::code_editor::color_error_marker;
					else if (line.find("warning") != std::string_view::npos)
						col = imgui::code_editor::color_warning_marker;

					_log_editor.colorize(line_pos_beg, line_pos_end, col);
				}
			}

			fclose(file);
		}

		_last_log_size = file_size;
	}

	uint32_t palette[imgui::code_editor::color_palette_max];
	std::copy_n(_editor_palette, imgui::code_editor::color_palette_max, palette);
	palette[imgui::code_editor::color_error_marker] = ImColor(COLOR_RED);
	palette[imgui::code_editor::color_warning_marker] = ImColor(COLOR_YELLOW);
	palette[imgui::code_editor::color_comment] = ImColor(100, 100, 255);

	_log_editor.render("##log", palette, true);
}
void reshade::runtime::draw_gui_about()
{
	// SHERBET 크레딧 블록
	sherbet::begin_card("##about_credit");
	ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.9f);
	ImGui::Text("Sherbet %s", sherbet::active_theme().display_name);
	ImGui::PopFont();
	ImGui::TextUnformatted("\xEC\xA0\x95\xEB\xA0\xAC\xEC\x9D\xB4 \xEB\xA7\x8C\xEB\x93\xA0 \xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80 \xEB\xA6\xAC\xEC\x89\x90\xEC\x9D\xB4\xEB\x93\x9C"); // "정렬이 만든 커스텀 리쉐이드"
	ImGui::Spacing();
	ImGui::TextLinkOpenURL(ICON_FK_COMMENTS "  \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEC\xB0\xB8\xEC\x97\xAC", SHERBET_DISCORD_URL); // "디스코드 참여"
	const std::string about_owner = sherbet::auth::effective_owner_name(_sherbet_auth);
	if (!about_owner.empty())
	{
		ImGui::Spacing();
		ImGui::Text(ICON_FK_OK "  \xEB\x93\xB1\xEB\xA1\x9D \xEC\x86\x8C\xEC\x9C\xA0\xEC\x9E\x90: %s", about_owner.c_str()); // "등록 소유자 :"
		if (SHERBET_ORDER_NO[0] != '\0')
			ImGui::Text("   \xEC\xA3\xBC\xEB\xAC\xB8 #%s", SHERBET_ORDER_NO); // "주문 #"
	}
	// SHERBET: 어느 디스코드 계정으로 로그인했는지(티켓 A9 — 다른 계정으로 로그인해 역할이 없다고 나왔다).
	// 로그아웃·다른 계정 로그인 경로는 따로 없어서 안내만 둔다.
	if (sherbet::auth::enabled() && _sherbet_auth.is_authed())
	{
		if (const std::string about_acc = _sherbet_auth.account_name(); !about_acc.empty())
		{
			ImGui::Spacing();
			ImGui::Text(ICON_FK_COMMENTS "  %s \xEA\xB3\x84\xEC\xA0\x95\xEC\x9C\xBC\xEB\xA1\x9C \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8\xEB\x8F\xBC \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94", about_acc.c_str()); // "%s 계정으로 로그인돼 있어요"
			ImGui::TextDisabled("%s", "\xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x9C \xEA\xB3\x84\xEC\xA0\x95\xEC\x9D\xB4 \xEC\x95\x84\xEB\x8B\x88\xEB\xA9\xB4 \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEB\xAC\xB8\xEC\x9D\x98\xEB\xA1\x9C \xEC\x95\x8C\xEB\xA0\xA4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"); // "구매한 계정이 아니면 디스코드 문의로 알려 주세요"
		}
	}
	sherbet::end_card();

	sherbet::begin_card("##about_warn");
	ImGui::PushStyleColor(ImGuiCol_Text, sherbet::status_color(sherbet::status::bad));
	ImGui::TextWrapped(ICON_FK_WARNING " \xEC\x9D\xB4 \xEB\xB9\x8C\xEB\x93\x9C\xEB\x8A\x94 \xEC\xA0\x95\xEB\xA0\xAC\xEC\x9D\xB4 \xEC\xA0\x9C\xEC\x9E\x91\xED\x95\x9C \xEA\xB5\xAC\xEB\xA7\xA4\xEC\x9E\x90 \xEC\xA0\x84\xEC\x9A\xA9 \xEB\xB9\x8C\xEB\x93\x9C\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4. \xEB\xAC\xB4\xEB\x8B\xA8 \xEB\xB0\xB0\xED\x8F\xAC\xC2\xB7\xEA\xB3\xB5\xEC\x9C\xA0 \xEC\x8B\x9C \xEB\xB8\x94\xEB\x9E\x99\xEB\xA6\xAC\xEC\x8A\xA4\xED\x8A\xB8 \xEC\xB6\x94\xEA\xB0\x80 \xEB\xB0\x8F \xED\x8C\x8C\xEC\x9D\xBC \xEC\x9E\xA0\xEA\xB8\x88 \xEC\xA1\xB0\xEC\xB9\x98\xEB\x90\xA9\xEB\x8B\x88\xEB\x8B\xA4.");
	ImGui::PopStyleColor();
	sherbet::end_card();
	ImGui::Spacing();

	ImGui::TextUnformatted("ReShade " VERSION_STRING_PRODUCT);

	ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("https://reshade.me").x, 0.0f); // SHERBET: 간격을 더하면 그만큼 오른쪽으로 넘쳐 끝 글자가 잘렸다
	ImGui::TextLinkOpenURL("https://reshade.me");

	ImGui::Separator();

	ImGui::PushTextWrapPos();

	ImGui::TextUnformatted(_("Developed and maintained by crosire."));
	ImGui::TextUnformatted(_("This project makes use of several open source libraries, licenses of which are listed below:"));

	if (ImGui::CollapsingHeader("ReShade", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_RESHADE);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}
	if (ImGui::CollapsingHeader("MinHook"))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_MINHOOK);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}
	if (ImGui::CollapsingHeader("Dear ImGui"))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_IMGUI);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}
	if (ImGui::CollapsingHeader("ImGuiColorTextEdit"))
	{
		ImGui::TextUnformatted("Copyright (C) 2017 BalazsJako\
\
Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the \"Software\"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:\
\
The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.\
\
THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.");
	}
	if (ImGui::CollapsingHeader("glad"))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_GLAD);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}
	if (ImGui::CollapsingHeader("UTF8-CPP"))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_UTFCPP);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}
	if (ImGui::CollapsingHeader("stb_image, stb_image_write"))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_STB);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}
	if (ImGui::CollapsingHeader("DDS loading from SOIL"))
	{
		ImGui::TextUnformatted("Jonathan \"lonesock\" Dummer");
	}
	if (ImGui::CollapsingHeader("fpng"))
	{
		ImGui::TextUnformatted("Public Domain (https://github.com/richgel999/fpng)");
	}
	if (ImGui::CollapsingHeader("SPIR-V"))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_SPIRV);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}
	if (ImGui::CollapsingHeader("Vulkan Memory Allocator"))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_VMA);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}
	if (ImGui::CollapsingHeader("OpenVR"))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_OPENVR);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}
	if (ImGui::CollapsingHeader("OpenXR"))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_OPENXR);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}
	if (ImGui::CollapsingHeader("Solarized"))
	{
		ImGui::TextUnformatted("Copyright (C) 2011 Ethan Schoonover\
\
Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the \"Software\"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:\
\
The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.\
\
THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.");
	}
	if (ImGui::CollapsingHeader("Fork Awesome"))
	{
		ImGui::TextUnformatted("Copyright (C) 2018 Fork Awesome (https://forkawesome.github.io)\
\
This Font Software is licensed under the SIL Open Font License, Version 1.1. (http://scripts.sil.org/OFL)");
	}
	if (ImGui::CollapsingHeader("libjxl simple lossless encoder"))
	{
		const resources::data_resource resource = resources::load_data_resource(IDR_LICENSE_S_JXL);
		ImGui::TextUnformatted(static_cast<const char *>(resource.data), static_cast<const char *>(resource.data) + resource.data_size);
	}

	ImGui::PopTextWrapPos();
}

// SHERBET: 카드 한 줄짜리 라벨 — 주어진 폭을 넘으면 말줄임표로 자른다.
// 카드 안에서 이름을 **줄바꿈시키면 안 된다**: 두 줄이 되는 순간 아래 액션 줄과 겹친다
// (그 겹침이 2026-07-31 실물 스크린샷의 「적용」 버튼이 작성자 이름을 덮은 바로 그 증상이다).
// ⚠️ UTF-8 코드포인트 경계에서만 자른다 — 바이트로 자르면 한글이 깨진 조각으로 남는다.
static std::string sherbet_ellipsize(const char *text, float max_w)
{
	if (text == nullptr || *text == '\0' || ImGui::CalcTextSize(text).x <= max_w)
		return text != nullptr ? text : "";

	static const char *const kEllipsis = "\xE2\x80\xA6"; // …
	const float ellipsis_w = ImGui::CalcTextSize(kEllipsis).x;

	std::string fit;
	for (const char *p = text; *p != '\0'; )
	{
		const char *q = p + 1;
		while ((static_cast<unsigned char>(*q) & 0xC0) == 0x80) // 이어지는 바이트를 전부 삼킨다
			++q;

		const std::string next = fit + std::string(p, q);
		if (ImGui::CalcTextSize(next.c_str()).x + ellipsis_w > max_w)
			break;

		fit = next;
		p = q;
	}
	return fit + kEllipsis;
}

// SHERBET: 조준점 마켓 — 「마켓」 탭의 세 번째 세그먼트.
//
// 왜 새 탭이 아니라 마켓 안인가: 진열·역할 잠금·「내 전용 불러오기」가 테마/프리셋과
// 완전히 같은 물건이다. 새 탭을 만들면 같은 UI 를 두 벌 유지하게 된다.
//
// **판정은 이 함수에 한 줄도 없다.** 무엇이 적용 가능한지(잠김/코드 불량), 되돌리기가
// 무엇을 가리키는지는 전부 sherbet_xhmarket.hpp 가 정하고 tools/sherbet_xhmarket_test.cpp
// 가 검증한다. 여기는 그 결과를 그리고 클릭을 전달할 뿐이다 — 서버가 보낸 코드가
// 신뢰할 수 없는 입력이기 때문에, 판정이 UI 로 새면 맥에서 검증할 방법이 사라진다.
//
// 비용: 이 함수는 마켓 탭의 조준점 세그먼트가 열려 있을 때만 호출된다. 카드 미리보기는
// 카드마다 build_crosshair 를 한 번 부르는데(작은 사각형 수십 개) 버퍼를 재사용하므로
// 프레임당 할당이 없다. 서버 목록은 /content/me 도착 시 한 번 파싱된 것을 읽기만 하고,
// 로컬 목록은 슬롯이 바뀔 때만 다시 만든다.
void reshade::runtime::draw_gui_crosshair_market()
{
	namespace xm = sherbet::xhmarket;

	static const char *const kXhIntro = "\xEB\xA7\x88\xEC\x9D\x8C\xEC\x97\x90 \xEB\x93\x9C\xEB\x8A\x94 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\x84 \xEA\xB3\xA8\xEB\x9D\xBC \xEB\xB0\x94\xEB\xA1\x9C \xEC\xA0\x81\xEC\x9A\xA9\xED\x95\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8 \xEA\xB3\xB5\xEC\x9C\xA0 \xEC\xBD\x94\xEB\x93\x9C \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C\xEC\x9E\x85\xEB\x8B\x88\xEB\x8B\xA4."; // "마음에 드는 조준점을 골라 바로 적용해요 — 발로란트 공유 코드 그대로입니다."
	static const char *const kXhUndoTitle = "\xEB\x90\x98\xEB\x8F\x8C\xEB\xA6\xAC\xEA\xB8\xB0"; // "되돌리기"
	static const char *const kXhUndoDesc = "\xEB\xA7\x88\xEC\xBC\x93\xEC\x97\x90\xEC\x84\x9C \xEC\xB2\x98\xEC\x9D\x8C \xEC\xA0\x81\xEC\x9A\xA9\xED\x95\x98\xEA\xB8\xB0 \xEC\xA7\x81\xEC\xA0\x84\xEC\x97\x90 \xEC\x93\xB0\xEB\x8D\x98 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\x84 \xEA\xB7\xB8\xEB\x8C\x80\xEB\xA1\x9C \xEA\xB0\x96\xEA\xB3\xA0 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94. \xEC\xB9\xB4\xEB\x93\x9C\xEB\xA5\xBC \xEC\x95\x84\xEB\xAC\xB4\xEB\xA6\xAC \xEB\x88\x8C\xEB\x9F\xAC\xEB\xB4\x90\xEB\x8F\x84 \xEC\x9D\xB4 \xEA\xB0\x92\xEC\x9D\x80 \xEB\xB0\x94\xEB\x80\x8C\xEC\xA7\x80 \xEC\x95\x8A\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4."; // "마켓에서 처음 적용하기 직전에 쓰던 조준점을 그대로 갖고 있어요. 카드를 아무리 눌러봐도 이 값은 바뀌지 않습니다."
	static const char *const kXhUndoBtn = "\xEC\x9B\x90\xEB\x9E\x98 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x90\x98\xEB\x8F\x8C\xEB\xA6\xAC\xEA\xB8\xB0"; // "원래 조준점으로 되돌리기"
	static const char *const kXhMine = "\xEB\x82\xB4 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90"; // "내 조준점"
	static const char *const kXhSaveBtn = "\xEC\xA7\x80\xEA\xB8\x88 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEC\xA0\x80\xEC\x9E\xA5"; // "지금 조준점 저장"
	static const char *const kXhNameHint = "\xEC\x9D\xB4\xEB\xA6\x84 (\xEB\xB9\x84\xEC\x9A\xB0\xEB\xA9\xB4 \xEC\x9E\x90\xEB\x8F\x99)"; // "이름 (비우면 자동)"
	static const char *const kXhMineEmpty = "\xEC\xA0\x80\xEC\x9E\xA5\xED\x95\x9C \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94. '\xEC\x97\x90\xEC\x9E\x84' \xED\x83\xAD\xEC\x97\x90\xEC\x84\x9C \xEB\xA7\x9E\xEC\xB6\x98 \xEB\x92\xA4 \xEC\x97\xAC\xEA\xB8\xB0\xEC\x84\x9C \xEC\xA0\x80\xEC\x9E\xA5\xED\x95\x98\xEB\xA9\xB4 \xEC\x96\xB8\xEC\xA0\x9C\xEB\x93\xA0 \xEB\x8F\x8C\xEC\x95\x84\xEC\x98\xAC \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94."; // "저장한 조준점이 없어요. 「에임」 탭에서 맞춘 뒤 여기서 저장하면 언제든 돌아올 수 있어요."
	static const char *const kXhServer = "\xEB\xB0\x9B\xEC\x9D\x80 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90"; // "받은 조준점"
	static const char *const kXhServerEmpty = "\xEB\xB0\x9B\xEC\x9D\x80 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94. \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8 \xED\x9B\x84 \xEC\x9C\x84 '\xEB\x82\xB4 \xEC\xA0\x84\xEC\x9A\xA9 \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEA\xB8\xB0'\xEB\xA1\x9C \xEB\xB0\x9B\xEC\x95\x84\xEC\x9A\x94."; // "받은 조준점이 없어요. 디스코드 로그인 후 위 「내 전용 불러오기」로 받아요."
	static const char *const kXhApply = "\xEC\xA0\x81\xEC\x9A\xA9"; // "적용"
	static const char *const kXhInUse = "\xEC\x82\xAC\xEC\x9A\xA9 \xEC\xA4\x91"; // "사용 중"
	static const char *const kXhLocked = "\xEC\x9E\xA0\xEA\xB9\x80"; // "잠김"
	static const char *const kXhBroken = "\xEC\x82\xAC\xEC\x9A\xA9 \xEB\xB6\x88\xEA\xB0\x80"; // "사용 불가"
	static const char *const kXhLockedTip = "\xEC\x9D\xB4 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\x80 \xEC\x95\x84\xEC\xA7\x81 \xEC\x9E\xA0\xEA\xB2\xA8 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C\xEC\x97\x90\xEC\x84\x9C \xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x98\xEB\xA9\xB4 \xEC\x97\xB4\xEB\xA6\xBD\xEB\x8B\x88\xEB\x8B\xA4"; // "이 조준점은 아직 잠겨 있어요 — 디스코드에서 구매하면 열립니다"
	static const char *const kXhBrokenTip = "\xEC\x9D\xB4 \xED\x95\xAD\xEB\xAA\xA9\xEC\x9D\x98 \xEC\xBD\x94\xEB\x93\x9C\xEB\xA5\xBC \xEC\x9D\xBD\xEC\x9D\x84 \xEC\x88\x98 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xED\x8C\x90\xEB\xA7\xA4\xEC\x9E\x90\xEC\x97\x90\xEA\xB2\x8C \xEC\x95\x8C\xEB\xA0\xA4 \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94"; // "이 항목의 코드를 읽을 수 없어요 — 판매자에게 알려 주세요"
	static const char *const kXhSaveFail = "\xEC\xA0\x80\xEC\x9E\xA5\xED\x95\x98\xEC\xA7\x80 \xEB\xAA\xBB\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\xA7\x80\xEA\xB8\x88 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEC\xBD\x94\xEB\x93\x9C\xEA\xB0\x80 \xEC\x98\xAC\xEB\xB0\x94\xEB\xA5\xB4\xEC\xA7\x80 \xEC\x95\x8A\xEA\xB1\xB0\xEB\x82\x98 \xEC\xB9\xB8\xEC\x9D\xB4 \xEA\xB0\x80\xEB\x93\x9D \xEC\xB0\xBC\xEC\x96\xB4\xEC\x9A\x94"; // "저장하지 못했어요 — 지금 조준점 코드가 올바르지 않거나 칸이 가득 찼어요"
	static const char *const kXhSaveOk = "\xEB\x82\xB4 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x97\x90 \xEC\xA0\x80\xEC\x9E\xA5\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94"; // "내 조준점에 저장했어요"
	static const char *const kXhApplied = "\xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9D\x84 \xEC\xA0\x81\xEC\x9A\xA9\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94 (\xEB\xB0\x9C\xEB\xA1\x9C\xEB\x9E\x80\xED\x8A\xB8 \xEB\xAA\xA8\xEB\x93\x9C\xEB\xA1\x9C \xEC\xBC\x9C\xEC\xA7\x91\xEB\x8B\x88\xEB\x8B\xA4)"; // "조준점을 적용했어요 (발로란트 모드로 켜집니다)"
	static const char *const kXhReverted = "\xEC\x9B\x90\xEB\x9E\x98 \xEC\x93\xB0\xEB\x8D\x98 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90\xEC\x9C\xBC\xEB\xA1\x9C \xEB\x90\x98\xEB\x8F\x8C\xEB\xA0\xB8\xEC\x96\xB4\xEC\x9A\x94"; // "원래 쓰던 조준점으로 되돌렸어요"
	static const char *const kXhDelTip = "\xEC\x9D\xB4 \xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEC\x82\xAD\xEC\xA0\x9C"; // "이 조준점 삭제"
	static const char *const kXhSlots = "\xEC\xB9\xB8"; // "칸"

	constexpr float kCardW = 172.0f;
	constexpr float kPreviewH = 96.0f;
	constexpr float kCardPad = 10.0f;

	// 카드 높이는 **폰트에서 계산한다**(예전엔 178px 고정이었다).
	// 담아야 하는 것: 여백 + 미리보기 + 이름 1줄 + 태그·작성자 1줄 + 액션 줄 + 여백.
	// 기본 폰트에서도 178px 로는 약 15px 이 모자랐고, 그래서 액션 줄을 카드 바닥에 놓는
	// SetCursorPosY 가 커서를 **위로** 되돌려 「적용」 버튼이 이미 그려둔 작성자 줄을 덮었다
	// ("Riot" → "ot", "Sherbet" → "bet" 으로 보이던 증상. 2026-07-31 실물 스크린샷).
	// ⚠️ 폰트 크기는 사용자가 설정에서 바꿀 수 있다 — 고정 픽셀로는 영영 못 맞춘다.
	const float kCardH = kCardPad * 2.0f + kPreviewH
		+ ImGui::GetStyle().ItemSpacing.y            // 미리보기 아래 간격
		+ ImGui::GetTextLineHeightWithSpacing() * 2.0f // 이름 줄 + 태그·작성자 줄
		+ ImGui::GetFrameHeight();                   // 액션 줄

	static int msg_kind = 0; // 0=없음 1=성공 2=실패
	// ⚠️ 함수 지역 static 은 탭을 떠나도, 오버레이를 닫았다 열어도 유지된다. 타이머가 없으면
	//    「저장했어요」 가 게임을 끌 때까지 화면에 붙어 있고, 더 나쁘게는 이미 해결된 빨간
	//    경고가 멀쩡한 새 코드 아래 그대로 남는다. _sherbet_content_done_timer 와 같은 규약.
	static float msg_timer = 0.0f;
	static std::string msg;
	static std::vector<sherbet::crosshair::quad> pv_quads; // 카드 미리보기 재사용 버퍼
	static char name_buf[64] = "";
	int pending_delete = -1; // 그리는 도중에 목록을 건드리지 않는다

	ImGui::TextWrapped("%s", kXhIntro);
	ImGui::Spacing();

	// 조준점 하나를 적용한다. **여기서만** 조준점이 바뀐다.
	auto apply_entry = [&](const xm::entry &e) {
		if (!e.applicable())
			return;
		sherbet::crosshair::profile tmp;
		// 매니페스트 파싱 때 이미 통과한 코드지만 적용 직전에 한 번 더 본다.
		// 실패하면 아무것도 바꾸지 않고 나간다 — '절반 적용' 이 구조적으로 불가능해진다.
		if (!sherbet::crosshair::parse_code(e.code, tmp).ok())
			return;
		std::string code;
		if (!xm::apply(_sherbet_xh_session, e, _sherbet_val_code, code))
			return;
		_sherbet_val_profile = tmp;
		_sherbet_val_code = code;
		_sherbet_val_on = true;         // 골랐으면 켜진다 — 한 번 클릭으로 끝나야 한다
		_sherbet_crosshair_on = false;  // 클래식과 같이 켜면 조준점이 두 개 겹쳐 보인다
		_sherbet_val_code_dirty = true; // 「에임」 탭 입력상자도 같은 코드를 보여주게
		msg_kind = 1; msg_timer = 4.0f;
		msg = kXhApplied;
		save_config();
	};

	// 카드 한 장. local_index >= 0 이면 삭제 버튼이 붙는다(내 조준점).
	auto draw_card = [&](const xm::entry &e, int local_index) {
		const sherbet::theme &t = sherbet::active_theme();
		const bool in_use = (_sherbet_xh_session.applied_id == e.id);
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(t.panel));
		ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(in_use ? t.accent : t.border));
		ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 14.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, in_use ? 2.0f : 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kCardPad, kCardPad));
		ImGui::BeginChild(e.id.c_str(), ImVec2(kCardW, kCardH), ImGuiChildFlags_Borders,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		{
			// ── 미리보기 ──
			// 공유 코드를 글자로 늘어놓으면 무엇을 고르는지 알 수 없다. 같은 기하 함수로
			// 카드마다 **실제 픽셀 크기** 그대로 그린다(배경은 게임처럼 어둡게).
			const float pw = ImGui::GetContentRegionAvail().x;
			const ImVec2 p0 = ImGui::GetCursorScreenPos();
			const ImVec2 p1(p0.x + pw, p0.y + kPreviewH);
			ImGui::Dummy(ImVec2(pw, kPreviewH));
			ImDrawList *const dl = ImGui::GetWindowDrawList();
			dl->AddRectFilled(p0, p1, IM_COL32(24, 25, 30, 255), 10.0f);
			if (e.applicable())
			{
				sherbet::draw_crosshair_preview(dl, p0, p1, e.parsed.primary, pv_quads);
			}
			else
			{
				// 잠김/불량은 그릴 조준점이 없다 — 이유를 아이콘으로 말한다(빈 칸 금지).
				const char *const icon = (e.state() == xm::entry_state::locked) ? ICON_FK_LOCK : ICON_FK_WARNING;
				const ImVec2 ts = ImGui::CalcTextSize(icon);
				dl->AddText(ImVec2((p0.x + p1.x - ts.x) * 0.5f, (p0.y + p1.y - ts.y) * 0.5f),
					sherbet::with_alpha(t.text_dim, 220), icon);
			}

			// 이름과 부제는 각각 **한 줄로 고정**한다(넘치면 말줄임표).
			// 줄바꿈을 허용하면 위에서 잡은 카드 높이 예산이 무너져 액션 줄과 겹친다.
			// 이름은 서버가 보내는 값이라 길이를 우리가 통제하지 못한다 — 여기서 막아야 한다.
			const float label_w = ImGui::GetContentRegionAvail().x;
			ImGui::TextUnformatted(sherbet_ellipsize(e.name.c_str(), label_w).c_str());
			if (!e.tag.empty() || !e.author.empty())
			{
				std::string meta = e.tag;
				if (!e.tag.empty() && !e.author.empty())
					meta += " \xC2\xB7 ";
				meta += e.author;
				ImGui::TextDisabled("%s", sherbet_ellipsize(meta.c_str(), label_w).c_str());
			}

			// 액션 줄은 카드 아래에 고정한다 — 이름 길이와 무관하게 버튼 위치가 흔들리지 않게.
			// ⚠️ ImMax 로 **뒤로는 절대 가지 않는다**. 위 내용이 예산을 넘겨도 커서를 되돌리지
			//    않으므로, 최악의 경우 버튼이 조금 내려갈 뿐 앞서 그린 글자를 덮어쓰지는 않는다.
			ImGui::SetCursorPosY(ImMax(ImGui::GetCursorPosY(), kCardH - kCardPad - ImGui::GetFrameHeight()));
			switch (e.state())
			{
			case xm::entry_state::ready:
				if (in_use)
					ImGui::TextDisabled("%s  %s", ICON_FK_OK, kXhInUse);
				else if (sherbet::pill_button(kXhApply, false))
					apply_entry(e);
				break;
			case xm::entry_state::locked:
				ImGui::TextDisabled("%s  %s", ICON_FK_LOCK, kXhLocked);
				ImGui::SetItemTooltip("%s", kXhLockedTip);
				break;
			case xm::entry_state::broken:
				ImGui::TextDisabled("%s  %s", ICON_FK_WARNING, kXhBroken);
				ImGui::SetItemTooltip("%s", kXhBrokenTip);
				break;
			}
			if (local_index >= 0)
			{
				ImGui::SameLine();
				if (ImGui::SmallButton(ICON_FK_TRASH))
					pending_delete = local_index;
				ImGui::SetItemTooltip("%s", kXhDelTip);
			}
		}
		ImGui::EndChild();
		ImGui::PopStyleVar(3);
		ImGui::PopStyleColor(2);
	};

	// 카드를 창 폭에 맞춰 줄바꿈하며 깐다.
	auto draw_grid = [&](const std::vector<xm::entry> &list, bool local) {
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		const float avail = ImGui::GetContentRegionAvail().x;
		int per_row = static_cast<int>((avail + spacing) / (kCardW + spacing));
		if (per_row < 1)
			per_row = 1;
		for (std::size_t i = 0; i < list.size(); ++i)
		{
			if (static_cast<int>(i) % per_row != 0)
				ImGui::SameLine();
			draw_card(list[i], local ? static_cast<int>(i) : -1);
		}
	};

	// ── 되돌리기 ─────────────────────────────────────────────────────────
	// 카드를 눌러보다 자기 조준점을 잃는 것이 이 기능의 최악의 결과다. 스냅샷이 있는
	// 동안은 맨 위에 계속 보여 준다(어디에 숨겨 두면 없는 것과 같다).
	if (xm::can_revert(_sherbet_xh_session))
	{
		sherbet::begin_card("##xh_undo");
		ImGui::Text("%s  %s", ICON_FK_UNDO, kXhUndoTitle);
		ImGui::TextDisabled("%s", kXhUndoDesc);
		if (sherbet::pill_button(kXhUndoBtn, false))
		{
			sherbet::crosshair::profile tmp;
			// 스냅샷은 설정 파일에 저장돼 있어 손으로 고쳐졌을 수 있다.
			// 파싱에 성공할 때만 소비한다 — 실패하면 못 쓰는 스냅샷을 버리고 알린다.
			if (sherbet::crosshair::parse_code(_sherbet_xh_session.undo_code, tmp).ok())
			{
				std::string code;
				if (xm::revert(_sherbet_xh_session, code))
				{
					_sherbet_val_profile = tmp;
					_sherbet_val_code = code;
					_sherbet_val_code_dirty = true;
					msg_kind = 1; msg_timer = 4.0f;
					msg = kXhReverted;
					save_config();
				}
			}
			else
			{
				_sherbet_xh_session.undo_code.clear();
				msg_kind = 2; msg_timer = 4.0f;
				msg = kXhBrokenTip;
				save_config();
			}
		}
		sherbet::end_card();
		ImGui::Spacing();
	}

	// ── 내 조준점 ────────────────────────────────────────────────────────
	ImGui::Text("%s  %s", ICON_FK_FLOPPY, kXhMine);
	ImGui::SameLine();
	ImGui::TextDisabled("%d / %d %s", static_cast<int>(_sherbet_xh_locals.size()),
		static_cast<int>(xm::kMaxLocals), kXhSlots);
	// ⚠️ 고정 220px 이면 폰트 24 부터 힌트가 "이름 (비우면 자…" 로 잘린다. 폰트를 따라간다.
	ImGui::SetNextItemWidth(ImMax(220.0f,
		9.0f * ImGui::GetFontSize() + _imgui_context->Style.FramePadding.x * 2.0f));
	ImGui::InputTextWithHint("##xh_name", kXhNameHint, name_buf, sizeof(name_buf));
	ImGui::SameLine();
	if (ImGui::Button(kXhSaveBtn))
	{
		std::string nm = name_buf;
		if (nm.empty())
			nm = std::string(kXhMine) + " " + std::to_string(_sherbet_xh_locals.size() + 1);
		// add_local 이 코드 유효성과 칸 수를 함께 판정한다(UI 는 조건을 다시 쓰지 않는다).
		if (xm::add_local(_sherbet_xh_locals, nm, _sherbet_val_code))
		{
			name_buf[0] = '\0';
			_sherbet_xh_locals_dirty = true;
			msg_kind = 1; msg_timer = 4.0f;
			msg = kXhSaveOk;
			save_config();
		}
		else
		{
			msg_kind = 2; msg_timer = 4.0f;
			msg = kXhSaveFail;
		}
	}

	msg_timer -= _imgui_context->IO.DeltaTime;
	if (msg_timer <= 0.0f)
		{ msg_kind = 0; msg.clear(); }
	if (msg_kind != 0 && !msg.empty())
	{
		ImVec4 c = (msg_kind == 2) ? sherbet::status_color(sherbet::status::bad) : sherbet::status_color(sherbet::status::good);
		c.w = ImMin(1.0f, msg_timer); // 마지막 1초 페이드
		ImGui::PushStyleColor(ImGuiCol_Text, c);
		ImGui::TextWrapped("%s  %s", (msg_kind == 2) ? ICON_FK_CANCEL : ICON_FK_OK, msg.c_str());
		ImGui::PopStyleColor();
	}
	ImGui::Spacing();

	if (_sherbet_xh_locals_dirty)
	{
		_sherbet_xh_locals_dirty = false;
		_sherbet_xh_local_cards = xm::local_entries(_sherbet_xh_locals);
	}
	if (_sherbet_xh_local_cards.empty())
		ImGui::TextDisabled("%s", kXhMineEmpty);
	else
		draw_grid(_sherbet_xh_local_cards, true);
	ImGui::Spacing();

	// ── 받은 조준점(서버) ────────────────────────────────────────────────
	ImGui::Separator();
	ImGui::Text("%s  %s", ICON_FK_SHOPPING_CART, kXhServer);
	const std::vector<xm::entry> &server_list = sherbet::content_crosshairs();
	if (server_list.empty())
		ImGui::TextDisabled("%s", kXhServerEmpty);
	else
		draw_grid(server_list, false);

	// 그리기가 끝난 뒤에 삭제한다 — 그리는 도중에 목록을 줄이면 카드가 반쯤 그려진다.
	if (pending_delete >= 0 && xm::remove_local(_sherbet_xh_locals, static_cast<std::size_t>(pending_delete)))
	{
		_sherbet_xh_locals_dirty = true;
		save_config();
	}
}

// ── SHERBET: 에임 트레이너 배선 ──────────────────────────────────────────────
// 판정·배치·점수는 전부 sherbet_aim.hpp 에 있다(호스트 테스트로 검증됨).
// 여기 있는 것은 그것을 게임에 물리는 배선과 그리기뿐이다.

// 매 프레임. 스프레이 샘플링과 **같은 자리**에서 같은 raw 델타를 나눠 받는다.
void reshade::runtime::sherbet_aim_frame(float dt, int raw_dx, int raw_dy, bool fire)
{
	// 워커 결과 수거는 판 상태와 무관하게 매 프레임 한다 — 아래에서 early-out 하면
	// 판을 안 하는 동안 받아온 리더보드가 영영 화면에 안 뜬다.
	{
		bool was_submit = false, updated = false;
		if (_sherbet_aim_net.take_board(_sherbet_aim_board, was_submit, updated))
			_sherbet_aim_board_ok = true;
		std::string err;
		if (_sherbet_aim_net.take_error(err))
		{
			_sherbet_aim_msg = err;
			_sherbet_aim_msg_timer = 6.0f;
		}
	}
	if (_sherbet_aim_msg_timer > 0.0f)
		_sherbet_aim_msg_timer = ImMax(0.0f, _sherbet_aim_msg_timer - dt);

	const sherbet::aim::phase ph = _sherbet_aim.current_phase();
	if (ph == sherbet::aim::phase::idle)
		return;

	// 오버레이를 열면 게임이 마우스를 못 받아 판이 성립하지 않는다(화면이 아예 안 돈다).
	// 진행 중이었다면 중단한다. 끝난 판(finished)은 결과를 봐야 하므로 남긴다.
	if (_show_overlay && (ph == sherbet::aim::phase::countdown || ph == sherbet::aim::phase::running))
	{
		_sherbet_aim.stop();
		return;
	}
	if (ph == sherbet::aim::phase::finished)
	{
		// ⚠️ 여기서 그냥 return 하면 **tick() 이 안 불려 결과 HUD 타이머가 멈춘다.**
		//    3초 뒤 사라지는 코드는 tick() 안에 있는데, 그 함수에 도달을 못 해서
		//    왼쪽 결과판이 게임 내내 화면에 눌어붙었다. 카메라와 사격은 건드리지 않고
		//    시간만 흘린다.
		//    (호스트 테스트는 tick() 을 직접 불러서 통과했다 — 끊긴 것은 배선이었다.)
		_sherbet_aim.tick(dt, _sherbet_aim_cam_yaw, _sherbet_aim_cam_pitch);
		return;
	}

	// 가상 카메라. **이 프레임에 들어온 입력만** 쓴다 — 화면 리드백은 몇 프레임 늦으므로
	// 여기 절대 끼우지 않는다. 스무딩·보간도 넣지 않는다(지연 0 이 이 기능의 생명이다).
	_sherbet_aim_cam_yaw = sherbet::aim::wrap_deg(
		_sherbet_aim_cam_yaw + static_cast<float>(raw_dx) * _sherbet_aim_dpc);
	// 마우스를 아래로 내리면(raw_dy +) 시야도 내려간다.
	//
	// ⚠️ **수평 모드는 세로 입력을 아예 안 받는다.** 이 모드는 세로를 무시하는 것이
	//    목적이라 세로를 쌓아 봐야 쓸 데가 없고, 쌓으면 오히려 해롭다:
	//    반동을 잡느라 마우스를 계속 내리면 우리 가상 카메라만 아래로 밀리는데
	//    (반동으로 올라간 것은 마우스 입력이 아니라서 우리는 못 본다), 시야가
	//    수평선에서 멀어질수록 구면 왜곡이 커져서 **세로로 까딱한 것이 표적의 가로
	//    위치를 흔든다.** 실측: 시야 -40° 에서 세로 1° 흔들림 = 가로 3.3px
	//    (헬 반지름의 40%), -60° 에서는 54%. 수평선 근처면 0.02px 로 무시할 수준이다.
	//    세로를 안 받으면 시야가 수평선에 머물러 그 왜곡이 원천적으로 0 이 된다.
	if (_sherbet_aim.current_mode() != sherbet::aim::mode::level)
		_sherbet_aim_cam_pitch = sherbet::aim::clamp_pitch(
			_sherbet_aim_cam_pitch - static_cast<float>(raw_dy) * _sherbet_aim_dpc);

	// ⚠️ 사격을 tick 보다 **먼저** 판정한다. 사용자가 클릭한 순간 화면에 있던 표적은
	//    지난 프레임에 그려진 위치다 — 먼저 움직이고 판정하면 안 보이던 자리로 채점한다.
	if (fire)
		_sherbet_aim.shoot(_sherbet_aim_cam_yaw, _sherbet_aim_cam_pitch);

	_sherbet_aim.tick(dt, _sherbet_aim_cam_yaw, _sherbet_aim_cam_pitch);

	// 방금 끝났으면 개인 최고 기록 갱신 + 리더보드 제출.
	if (_sherbet_aim.current_phase() == sherbet::aim::phase::finished && !_sherbet_aim_trial)
	{
		const int li = static_cast<int>(_sherbet_aim.current_level());
		const int di = static_cast<int>(_sherbet_aim.current_duration());
		const int mi = static_cast<int>(_sherbet_aim.current_mode());
		if (li >= 0 && li < sherbet::aim::kLevelCount && di >= 0 && di < sherbet::aim::kDurationCount &&
			mi >= 0 && mi < sherbet::aim::kModeCount)
			if (_sherbet_aim.result().hits > _sherbet_aim_best[li][di][mi])
			{
				_sherbet_aim_best[li][di][mi] = _sherbet_aim.result().hits;
				save_config();
			}

		// 순위에 올라가는 길이만 보낸다(10초는 연습용). 판당 정확히 한 번.
		if (!_sherbet_aim_submitted && sherbet::aim::ranked(_sherbet_aim.current_duration()) &&
			sherbet::auth::enabled() && _sherbet_auth.is_authed())
		{
			_sherbet_aim_submitted = true;
			_sherbet_aim_net.begin_submit(_sherbet_auth.token(), _sherbet_aim.current_level(),
				_sherbet_aim.current_duration(), _sherbet_aim.current_mode(),
				_sherbet_aim.result().hits, _sherbet_aim.result().shots);
			// 제출 응답에 갱신된 표가 같이 오므로 화면 표를 이 조합으로 맞춰 둔다.
			// 판이 끝나면 순위가 저절로 보인다 — 요청을 한 번 더 보내지 않는다.
			_sherbet_aim_board_level = static_cast<int>(_sherbet_aim.current_level());
			_sherbet_aim_board_duration = static_cast<int>(_sherbet_aim.current_duration());
			_sherbet_aim_board_mode = static_cast<int>(_sherbet_aim.current_mode());
		}
	}
}

// 오버레이가 닫힌 채로 화면에 그린다 — 카운트다운, 표적, 좌측 HUD.
// 조준점·궤적과 같은 ForegroundDrawList 라 오버레이 게이트 바깥이다.
void reshade::runtime::draw_sherbet_aim_overlay()
{
	const sherbet::aim::phase ph = _sherbet_aim.current_phase();
	if (ph == sherbet::aim::phase::idle || _show_overlay)
		return;

	// 판이 끝나면 결과판을 잠깐 더 보여주고 지운다. 안 지우면 게임을 계속하는 내내
	// 왼쪽에 눌어붙어 있다. 마지막 0.7초는 서서히 흐려진다(툭 사라지면 놀란다).
	float hud_a = 1.0f;
	if (ph == sherbet::aim::phase::finished)
	{
		const float since = _sherbet_aim.since_finish();
		if (since >= sherbet::aim::kResultHudSeconds)
			return;
		hud_a = ImClamp((sherbet::aim::kResultHudSeconds - since) / 0.7f, 0.0f, 1.0f);
	}
	// 알파 한 곳에서만 곱한다 — 색마다 따로 계산하면 하나 빠뜨려도 눈에 잘 안 띈다.
	auto fade = [hud_a](ImU32 c) -> ImU32 {
		const unsigned a = static_cast<unsigned>(((c >> IM_COL32_A_SHIFT) & 0xFF) * hud_a);
		return (c & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
	};

	const ImGuiViewport *const vp = ImGui::GetMainViewport();
	ImDrawList *const dl = ImGui::GetForegroundDrawList();
	const sherbet::theme &t = sherbet::active_theme();
	const float W = vp->Size.x, H = vp->Size.y;

	// ── 카운트다운 ───────────────────────────────────────────────────────────
	if (ph == sherbet::aim::phase::countdown)
	{
		const int n = _sherbet_aim.countdown_display();
		if (n > 0)
		{
			char buf[8];
			snprintf(buf, sizeof(buf), "%d", n);
			// 숫자가 바뀌는 순간 크게, 1초에 걸쳐 잦아든다.
			//
			// ⚠️ **폰트 크기를 매 프레임 연속으로 바꾸면 안 된다.** ImGui 1.92 는 동적
			//    아틀라스라 요청한 크기마다 글리프를 새로 굽고 텍스처를 올린다. 여기 크기가
			//    1080p 에서 약 237px 인데 그걸 매 프레임 새로 구우면 카운트다운 5초 동안
			//    프레임이 바닥난다(1.7.0 에서 실제로 겪음).
			//    크기를 6단계로 양자화해 구운 결과가 재사용되게 한다 — 눈으로는 차이가 없다.
			//    이 코드베이스가 폰트 크기에 고정 상수만 쓰는 이유가 이것이다.
			const float frac = std::fmod(_sherbet_aim.countdown_remaining(), 1.0f);
			const float base = ImMin(W, H) * 0.22f;
			const int steps = static_cast<int>(frac * 6.0f); // 0~5
			const float sz = base * (1.0f + 0.05f * static_cast<float>(steps));
			const ImVec2 ts = _sherbet_title_font->CalcTextSizeA(sz, FLT_MAX, 0.0f, buf);
			const ImVec2 p(vp->Pos.x + (W - ts.x) * 0.5f, vp->Pos.y + (H - ts.y) * 0.5f);
			dl->AddText(_sherbet_title_font, sz, ImVec2(p.x + 3.0f, p.y + 3.0f), IM_COL32(0, 0, 0, 150), buf);
			dl->AddText(_sherbet_title_font, sz, p, sherbet::with_alpha(t.accent, 240), buf);
		}
		return; // 카운트다운 중에는 표적을 미리 보여주지 않는다(반응 시간 측정이 무의미해진다)
	}

	// ── 표적 ─────────────────────────────────────────────────────────────────
	if (ph == sherbet::aim::phase::running)
	{
		const sherbet::aim::target &tg = _sherbet_aim.current_target();
		float sx = 0.0f, sy = 0.0f;
		// ⚠️ 각도를 그냥 빼서 투영하면 카메라가 수평(pitch 0)일 때만 맞다. 위아래를 보고
		//    있으면 같은 높이의 표적이 화면에서 아래로 휘어야 하는데 늘 한가운데 줄에
		//    그려진다. project_from 은 카메라 기저로 회전시켜 정확히 계산한다.
		if (sherbet::aim::project_from(_sherbet_aim_cam_yaw, _sherbet_aim_cam_pitch,
				tg.yaw, tg.pitch, _sherbet_aim_fov, W, H, sx, sy))
		{
			// 화면 반지름 — 표적에서 반지름만큼 떨어진 점을 같이 투영해 픽셀 거리로 잰다.
			// 각도를 픽셀로 직접 환산하면 화면 가장자리에서 어긋난다(원근).
			// ⚠️ 반드시 target_radius_deg()(거리 배율 포함)를 쓴다 — 판정과 같은 값이어야
			//    "보이는 크기 = 맞는 크기" 가 성립한다.
			const float rad = _sherbet_aim.target_radius_deg();
			float ey = 0.0f, ep = 0.0f, ex = 0.0f, eyy = 0.0f;
			sherbet::aim::direction_at(tg.yaw, tg.pitch, rad, 0.0f, ey, ep);
			float r_px = 8.0f;
			if (sherbet::aim::project_from(_sherbet_aim_cam_yaw, _sherbet_aim_cam_pitch,
					ey, ep, _sherbet_aim_fov, W, H, ex, eyy))
			{
				const float dx = ex - sx, dy = eyy - sy;
				r_px = std::sqrt(dx * dx + dy * dy);
			}
			if (r_px < 3.0f) r_px = 3.0f;

			const ImVec2 c(vp->Pos.x + sx, vp->Pos.y + sy);

			// ── 구(球) 음영 ──────────────────────────────────────────────────
			// 셰이더 없이 동심원을 겹쳐 그린다. 안쪽으로 갈수록 중심을 광원 쪽으로
			// 조금씩 밀고 색을 밝게 보간하면 평평한 원이 공처럼 읽힌다.
			// 도형만 그리므로 폰트 아틀라스와 무관하다 — 크기가 매 프레임 변해도 안전하다.
			const ImVec2 lightdir(-0.42f, -0.42f); // 좌상단 광원
			// 단계 수를 반지름에 맞춘다. 작은 표적에 16단계는 낭비고 뭉개져 보인다.
			const int steps = ImClamp(static_cast<int>(r_px / 2.0f), 4, 16);

			// 바닥 그림자 — 배경에서 떠 보이게. 표적 뒤에 먼저 깔린다.
			dl->AddCircleFilled(ImVec2(c.x + r_px * 0.10f, c.y + r_px * 0.16f), r_px * 1.02f,
				fade(IM_COL32(0, 0, 0, 90)), 24);

			const ImVec4 acc = ImGui::ColorConvertU32ToFloat4(t.accent);
			for (int i = 0; i < steps; ++i)
			{
				const float u = static_cast<float>(i) / static_cast<float>(steps); // 0=바깥 1=안
				const float rr = r_px * (1.0f - u * 0.96f);
				if (rr < 0.6f)
					break;
				const ImVec2 cc(c.x + lightdir.x * r_px * u * 0.55f, c.y + lightdir.y * r_px * u * 0.55f);
				// 바깥은 어둡게(0.45배), 광원 쪽 안쪽은 흰색으로 수렴.
				const float k = 0.45f + 0.55f * u;
				const float w = u * u * 0.85f; // 흰색 섞이는 정도 — 안쪽에서 급격히
				const ImU32 col = ImGui::GetColorU32(ImVec4(
					acc.x * k + (1.0f - acc.x * k) * w,
					acc.y * k + (1.0f - acc.y * k) * w,
					acc.z * k + (1.0f - acc.z * k) * w,
					0.95f));
				dl->AddCircleFilled(cc, rr, fade(col), 24);
			}

			// 반사광 점 하나 — 이것만으로도 뇌가 구로 인식한다.
			dl->AddCircleFilled(ImVec2(c.x + lightdir.x * r_px * 0.95f, c.y + lightdir.y * r_px * 0.95f),
				ImMax(1.0f, r_px * 0.16f), fade(IM_COL32(255, 255, 255, 230)), 12);

			// 바깥 테두리 — 배경이 밝을 때 윤곽이 사라지지 않게.
			dl->AddCircle(c, r_px, fade(IM_COL32(255, 255, 255, 190)), 28, ImMax(1.0f, r_px * 0.06f));
		}
	}

	// ── 좌측 HUD ─────────────────────────────────────────────────────────────
	// 조준 중엔 눈이 표적에 있다. 왼쪽은 주변시라 글자를 못 읽는다 — 큰 숫자와 색으로
	// 안 읽고도 알 수 있어야 한다. 자세한 것은 판이 끝난 뒤 오버레이에서 본다.
	{
		const sherbet::aim::stats &st = _sherbet_aim.result();
		const float lh = ImGui::GetTextLineHeightWithSpacing();
		const float pad = 12.0f;
		const float bw = 190.0f;
		const ImVec2 p0(vp->Pos.x + 28.0f, vp->Pos.y + H * 0.30f);
		const float bh = lh * 6.5f + pad * 2.0f;
		dl->AddRectFilled(p0, ImVec2(p0.x + bw, p0.y + bh), fade(IM_COL32(12, 12, 16, 175)), 12.0f);

		float y = p0.y + pad;
		char buf[96];

		// 명중 수 — 제일 큰 글씨. 이게 곧 점수다.
		snprintf(buf, sizeof(buf), "%d", st.hits);
		// ⚠️ ImGui::GetFontSize() 를 쓰면 안 된다. 그건 **직전에 그린 창**의 폰트 크기라
		//    프레임마다 값이 달라질 수 있고, 크기가 달라지면 동적 아틀라스가 글리프를
		//    다시 굽는다(카운트다운에서 프레임이 바닥난 것과 같은 원인).
		//    이 코드베이스가 FontSizeBase 를 쓰는 이유가 이것이다 — 항상 같은 값이다.
		const float big = _imgui_context->Style.FontSizeBase * 2.2f;
		dl->AddText(_sherbet_title_font, big, ImVec2(p0.x + pad, y), fade(sherbet::with_alpha(t.text, 245)), buf);
		dl->AddText(ImVec2(p0.x + pad + _sherbet_title_font->CalcTextSizeA(big, FLT_MAX, 0.0f, buf).x + 6.0f,
			y + big * 0.45f), fade(sherbet::with_alpha(t.text_dim, 220)),
			"\xEB\xAA\x85\xEC\xA4\x91"); // "명중"
		y += big + 4.0f;

		// 남은 시간 + 막대. 숫자를 안 읽어도 줄어드는 게 보인다.
		const float total = _sherbet_aim.total_seconds(); // 맛보기는 duration 과 다르다
		const float left = _sherbet_aim.time_left();
		snprintf(buf, sizeof(buf), "%d:%02d", static_cast<int>(left) / 60, static_cast<int>(left) % 60);
		dl->AddText(ImVec2(p0.x + pad, y), fade(sherbet::with_alpha(t.text, 230)), buf);
		y += lh;
		const float bar_w = bw - pad * 2.0f;
		const float frac = total > 0.0f ? ImClamp(left / total, 0.0f, 1.0f) : 0.0f;
		dl->AddRectFilled(ImVec2(p0.x + pad, y), ImVec2(p0.x + pad + bar_w, y + 6.0f), fade(IM_COL32(255, 255, 255, 40)), 3.0f);
		dl->AddRectFilled(ImVec2(p0.x + pad, y), ImVec2(p0.x + pad + bar_w * frac, y + 6.0f),
			fade(sherbet::with_alpha(t.accent, 235)), 3.0f);
		y += 6.0f + lh * 0.5f;

		// 내 최고기록 대비 — "잘하고 있나" 에 즉답하는 자리. 색만 봐도 안다.
		const int li = static_cast<int>(_sherbet_aim.current_level());
		const int di = static_cast<int>(_sherbet_aim.current_duration());
		const int mi = static_cast<int>(_sherbet_aim.current_mode());
		const int best = (li >= 0 && li < sherbet::aim::kLevelCount && di >= 0 && di < sherbet::aim::kDurationCount &&
			mi >= 0 && mi < sherbet::aim::kModeCount) ? _sherbet_aim_best[li][di][mi] : 0;
		if (best > 0 && total > 0.0f)
		{
			const float done = 1.0f - frac;                       // 진행률
			const int pace = static_cast<int>(static_cast<float>(best) * done + 0.5f);
			const int diff = st.hits - pace;
			dl->AddText(ImVec2(p0.x + pad, y), fade(sherbet::with_alpha(t.text_dim, 200)),
				"\xEB\x82\xB4 \xEC\xB5\x9C\xEA\xB3\xA0\xEA\xB8\xB0\xEB\xA1\x9D\xEB\xB3\xB4\xEB\x8B\xA4"); // "내 최고기록보다"
			y += lh;
			ImVec4 cv = sherbet::status_color(diff >= 0 ? sherbet::status::good : sherbet::status::bad);
			// 개수 비교라 "앞섬/뒤짐"(경주) 보다 "높음/낮음"(수량) 이 맞다.
			snprintf(buf, sizeof(buf), "%s %d\xEA\xB0\x9C %s", diff >= 0 ? ICON_FK_ARROW_UP : ICON_FK_ARROW_DOWN,
				diff >= 0 ? diff : -diff,
				diff >= 0 ? "\xEB\x86\x92\xEC\x9D\x8C" : "\xEB\x82\xAE\xEC\x9D\x8C"); // "높음"/"낮음"
			dl->AddText(ImVec2(p0.x + pad, y), fade(ImGui::GetColorU32(cv)), buf);
			y += lh * 1.2f;
		}

		// 정확도 + 최근 6발
		snprintf(buf, sizeof(buf), "%s %.0f%%", "\xEC\xA0\x95\xED\x99\x95\xEB\x8F\x84", sherbet::aim::accuracy(st) * 100.0f); // "정확도"
		dl->AddText(ImVec2(p0.x + pad, y), fade(sherbet::with_alpha(t.text, 225)), buf);
		y += lh;
		float dotx = p0.x + pad + 5.0f;
		for (int i = 0; i < 6 && i < _sherbet_aim.shot_history_count(); ++i)
		{
			const bool hit = _sherbet_aim.shot_history(i);
			if (hit)
				dl->AddCircleFilled(ImVec2(dotx, y + 6.0f), 4.0f, fade(sherbet::with_alpha(t.accent, 235)), 12);
			else
				dl->AddCircle(ImVec2(dotx, y + 6.0f), 4.0f, fade(IM_COL32(200, 200, 200, 150)), 12, 1.5f);
			dotx += 13.0f;
		}

		if (ph == sherbet::aim::phase::finished)
		{
			dl->AddText(ImVec2(p0.x, p0.y + bh + 8.0f), fade(sherbet::with_alpha(t.text_dim, 215)),
				"\xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4\xEB\xA5\xBC \xEC\x97\xB4\xEB\xA9\xB4 \xEA\xB2\xB0\xEA\xB3\xBC\xEB\xA5\xBC \xEB\xB3\xBC \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94"); // "오버레이를 열면 결과를 볼 수 있어요"
		}
	}
}

// SHERBET: 「에임 랩」 탭.
//
// 이 탭은 게임 메모리를 읽지 않는다. 마우스 입력으로 가상 카메라를 굴리고, 표적을
// 그 방향 공간에 놓고, 클릭한 순간의 각거리로 판정할 뿐이다. 총은 게임에서 실제로
// 나가지만 우리는 그 결과를 모른다 — 우리가 채점하는 것은 **조준**이지 킬이 아니다.
void reshade::runtime::draw_gui_aimlab()
{
	using namespace sherbet;

	ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.6f);
	ImGui::TextUnformatted(ICON_FK_BULLSEYE "  \xEC\x97\x90\xEC\x9E\x84 \xEB\x9E\xA9"); // "에임 랩"
	ImGui::PopFont();
	ImGui::Spacing();

	const bool unlocked = sherbet_feature_unlocked("aimlab");

	// 판 시작. 오버레이를 닫는다 — 열려 있으면 게임이 마우스를 못 받아 조준이 성립하지 않는다.
	auto start_run = [&](bool trial) {
		_sherbet_aim_trial = trial;
		_sherbet_aim_submitted = false; // 판마다 정확히 한 번만 보낸다
		_sherbet_aim_cam_yaw = 0.0f;
		_sherbet_aim_cam_pitch = 0.0f;
		const aim::level lv = static_cast<aim::level>(ImClamp(_sherbet_aim_level, 0, aim::kLevelCount - 1));
		const aim::duration du = trial
			? aim::duration::s10
			: static_cast<aim::duration>(ImClamp(_sherbet_aim_duration, 0, aim::kDurationCount - 1));
		// 시드는 매판 달라야 한다. 테스트에서는 주입하지만 실전에서는 시각으로 흩는다.
		const std::uint32_t seed = static_cast<std::uint32_t>(ImGui::GetTime() * 100000.0)
			^ (static_cast<std::uint32_t>(_sherbet_aim.result().shots) * 2654435761u) ^ 0xA5A5A5A5u;
		const aim::mode md = static_cast<aim::mode>(ImClamp(_sherbet_aim_mode, 0, aim::kModeCount - 1));
		// 맛보기는 판 길이 선택지에 없는 고정 길이로 돈다.
		_sherbet_aim.start(lv, du, seed, 0.0f, 0.0f, _sherbet_aim_fov,
			trial ? aim::kTrialSeconds : 0.0f, md);
		_show_overlay = false;
	};

	// ── 잠금 상태: 판매 카드 + 맛보기 ────────────────────────────────────────
	if (!unlocked)
	{
		if (const paid::feature *const f = paid::find("aimlab"))
		{
			sherbet::begin_card("##aimlab_lock");
			sherbet_draw_lock_header(*f);
			ImGui::Spacing();
			// 말로 파는 대신 손에 쥐여 준다. 10초는 몸풀기 길이 그대로라, 정식이 60초라는
			// 걸 보면 차이가 바로 읽힌다. 횟수 제한은 두지 않는다 — 반복해도 난이도를
			// 못 고르고 기록도 안 남아서 "제대로 된 판" 이 되지 않는다.
			if (sherbet::pill_button(ICON_FK_PLAY "  \xEB\xA7\x9B\xEB\xB3\xB4\xEA\xB8\xB0 5\xEC\xB4\x88", true)) // "맛보기 5초"
				start_run(true);
			ImGui::Spacing();
			sherbet_draw_lock_footer(*f);
			sherbet::end_card();
		}
		ImGui::Spacing();
	}

	// ── 판 설정 ──────────────────────────────────────────────────────────────
	// 앱의 다른 탭처럼 카드로 감싸고, 알약 줄마다 왼쪽에 이름을 붙인다.
	// 이름 없이 알약만 세 줄 늘어놓으면 뭘 고르는 건지 알 수 없다.
	ImGui::BeginDisabled(!unlocked);
	sherbet::begin_card("##aimlab_setup");
	{
		// 라벨 열 폭 — 폰트 상대값이어야 폰트를 키워도 알약이 라벨을 덮지 않는다.
		const float col = 4.2f * ImGui::GetFontSize();
		auto row_label = [&](const char *s) {
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("%s", s);
			ImGui::SameLine(col);
		};

		static const char *const kLv[aim::kLevelCount] = {
			"\xEC\x89\xAC\xEC\x9B\x80",         // "쉬움"
			"\xEB\xB3\xB4\xED\x86\xB5",         // "보통"
			"\xEC\x96\xB4\xEB\xA0\xA4\xEC\x9B\x80", // "어려움"
			"\xED\x97\xAC",                     // "헬"
		};
		row_label("\xEB\x82\x9C\xEC\x9D\xB4\xEB\x8F\x84"); // "난이도"
		for (int i = 0; i < aim::kLevelCount; ++i)
		{
			if (i != 0) ImGui::SameLine();
			if (sherbet::pill_button(kLv[i], _sherbet_aim_level == i))
			{
				_sherbet_aim_level = i;
				save_config();
			}
		}

		// ── 방식 ─────────────────────────────────────────────────────────────
		static const char *const kMd[aim::kModeCount] = {
			"\xEC\x9E\x90\xEC\x9C\xA0",   // "자유"
			"\xEC\x88\x98\xED\x8F\x89",   // "수평"
		};
		row_label("\xEB\xB0\xA9\xEC\x8B\x9D"); // "방식"
		for (int i = 0; i < aim::kModeCount; ++i)
		{
			if (i != 0) ImGui::SameLine();
			if (sherbet::pill_button(kMd[i], _sherbet_aim_mode == i))
			{
				_sherbet_aim_mode = i;
				save_config();
			}
		}

		// ── 판 길이 ──────────────────────────────────────────────────────────
		// 트로피가 붙은 것만 순위에 올라간다는 게 문구 없이 읽힌다.
		static const char *const kDu[aim::kDurationCount] = { "10\xEC\xB4\x88", "30\xEC\xB4\x88", "60\xEC\xB4\x88" };
		row_label("\xEC\x8B\x9C\xEA\xB0\x84"); // "시간"
		for (int i = 0; i < aim::kDurationCount; ++i)
		{
			if (i != 0) ImGui::SameLine();
			char lbl[48];
			if (aim::ranked(static_cast<aim::duration>(i)))
				snprintf(lbl, sizeof(lbl), "%s  " ICON_FK_TROPHY, kDu[i]);
			else
				snprintf(lbl, sizeof(lbl), "%s", kDu[i]);
			if (sherbet::pill_button(lbl, _sherbet_aim_duration == i))
			{
				_sherbet_aim_duration = i;
				save_config();
			}
		}

		ImGui::Spacing();
		if (_sherbet_aim_mode == static_cast<int>(aim::mode::level))
		{
			ImGui::TextDisabled("%s", "\xEC\x8B\xA4\xEC\xA0\x84\xEC\x97\x90\xEC\x84\x9C\xEB\x8A\x94 \xEB\x8C\x80\xEB\xB6\x80\xEB\xB6\x84 \xEA\xB0\x99\xEC\x9D\x80 \xEB\x86\x92\xEC\x9D\xB4\xEC\x97\x90 \xEC\x84\x9C \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEC\x88\x98\xED\x8F\x89\xEC\x9D\x80 \xEC\xA2\x8C\xEC\x9A\xB0\xEB\xA1\x9C\xEB\xA7\x8C \xEC\xA1\xB0\xEC\xA4\x80\xED\x95\xB4\xEC\x9A\x94"); // 수평 설명
			// 반동을 잡느라 화면을 내려도 표적은 안 따라 내려간다는 것을 **미리** 말해 준다.
			// 안 적어 두면 "왜 안 올라가지" 하고 세로를 맞추려 애쓰게 된다(사용자 요청).
			ImGui::TextDisabled("%s", "\xEC\x9B\x90\xEC\x9D\x80 \xED\x95\xAD\xEC\x83\x81 \xED\x99\x94\xEB\xA9\xB4 \xEC\xA4\x91\xEC\x95\x99 \xEB\x86\x92\xEC\x9D\xB4\xEC\x97\x90\xEB\xA7\x8C \xEB\x96\xA0\xEC\x9A\x94 - \xEC\x9C\x84\xEC\x95\x84\xEB\x9E\x98\xEB\x8A\x94 \xEC\x8B\xA0\xEA\xB2\xBD \xEC\x95\x88 \xEC\x93\xB0\xEC\x85\x94\xEB\x8F\x84 \xEB\x90\xA9\xEB\x8B\x88\xEB\x8B\xA4"); // "원은 항상 화면 중앙 높이에만 떠요 - 위아래는 신경 안 쓰셔도 됩니다"
			ImGui::TextDisabled("%s", "\xED\x99\x94\xEB\xA9\xB4\xEC\x9D\x84 \xEB\x82\xB4\xEB\xA6\xAC\xEB\xA9\xB4\xEC\x84\x9C \xEC\x8F\xB4\xEB\x8F\x84 \xEA\xB0\x99\xEC\x9D\x80 \xEC\x88\x98\xED\x8F\x89\xEC\x97\x90 \xEA\xB3\x84\xEC\x86\x8D \xEB\x9C\xB9\xEB\x8B\x88\xEB\x8B\xA4"); // "화면을 내리면서 쏴도 같은 수평에 계속 뜹니다"
		}
		if (!aim::ranked(static_cast<aim::duration>(ImClamp(_sherbet_aim_duration, 0, aim::kDurationCount - 1))))
			ImGui::TextDisabled("%s", "10\xEC\xB4\x88\xEB\x8A\x94 \xEC\x97\xB0\xEC\x8A\xB5\xEC\x9A\xA9\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB8\xB0\xEB\xA1\x9D\xEC\x9D\x80 30\xEC\xB4\x88\xEC\x99\x80 60\xEC\xB4\x88\xEB\xA7\x8C \xEC\x98\xAC\xEB\x9D\xBC\xEA\xB0\x80\xEC\x9A\x94"); // "10초는 연습용이에요 — 기록은 30초와 60초만 올라가요"

		ImGui::Spacing();
		if (sherbet::pill_button(ICON_FK_PLAY "  \xEC\x8B\x9C\xEC\x9E\x91", true)) // "시작"
			start_run(false);
	}
	sherbet::end_card();
	ImGui::EndDisabled();

	// ── 결과 ─────────────────────────────────────────────────────────────────
	if (_sherbet_aim.current_phase() == aim::phase::finished)
	{
		const aim::stats &st = _sherbet_aim.result();
		ImGui::Spacing();
		sherbet::begin_card("##aimlab_result");
		ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.8f);
		ImGui::Text("%d", st.hits);
		ImGui::PopFont();
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextDisabled("%s", "\xEB\xAA\x85\xEC\xA4\x91"); // "명중"

		ImGui::Text("%s %.0f%%   (%d / %d)", "\xEC\xA0\x95\xED\x99\x95\xEB\x8F\x84", // "정확도"
			aim::accuracy(st) * 100.0f, st.hits, st.shots);
		ImGui::TextDisabled("%.2f / \xEC\xB4\x88", aim::per_second(st, _sherbet_aim.total_seconds()));

		if (_sherbet_aim_trial)
			ImGui::TextDisabled("%s", "\xEC\x97\xB0\xEC\x8A\xB5 \xED\x8C\x90\xEC\x9D\xB4\xEB\x9D\xBC \xEA\xB8\xB0\xEB\xA1\x9D\xEC\x97\x90 \xEC\x95\x88 \xEC\x98\xAC\xEB\x9D\xBC\xEA\xB0\x80\xEC\x9A\x94"); // "연습 판이라 기록에 안 올라가요"
		else if (!aim::ranked(_sherbet_aim.current_duration()))
			ImGui::TextDisabled("%s", "\xEC\x97\xB0\xEC\x8A\xB5 \xED\x8C\x90\xEC\x9D\xB4\xEB\x9D\xBC \xEA\xB8\xB0\xEB\xA1\x9D\xEC\x97\x90 \xEC\x95\x88 \xEC\x98\xAC\xEB\x9D\xBC\xEA\xB0\x80\xEC\x9A\x94");

		ImGui::Spacing();
		if (sherbet::pill_button(ICON_FK_REFRESH "  \xEB\x8B\xA4\xEC\x8B\x9C \xED\x95\x98\xEA\xB8\xB0", true)) // "다시 하기"
			start_run(_sherbet_aim_trial);
		sherbet::end_card();
	}

	// ── 리더보드 ─────────────────────────────────────────────────────────────
	ImGui::Spacing();
	if (ImGui::CollapsingHeader(ICON_FK_USERS "  \xEB\xA6\xAC\xEB\x8D\x94\xEB\xB3\xB4\xEB\x93\x9C", ImGuiTreeNodeFlags_DefaultOpen)) // "리더보드"
	{
		const aim::duration cur_du = static_cast<aim::duration>(ImClamp(_sherbet_aim_duration, 0, aim::kDurationCount - 1));
		const aim::level cur_lv = static_cast<aim::level>(ImClamp(_sherbet_aim_level, 0, aim::kLevelCount - 1));
		const aim::mode cur_md = static_cast<aim::mode>(ImClamp(_sherbet_aim_mode, 0, aim::kModeCount - 1));

		if (!aim::ranked(cur_du))
		{
			// 조용히 빈 표를 보여주면 10초로 잘 나온 사람이 순위를 찾다가 헤맨다.
			ImGui::TextDisabled("%s", "10\xEC\xB4\x88\xEB\x8A\x94 \xEC\x97\xB0\xEC\x8A\xB5\xEC\x9A\xA9\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB8\xB0\xEB\xA1\x9D\xEC\x9D\x80 30\xEC\xB4\x88\xEC\x99\x80 60\xEC\xB4\x88\xEB\xA7\x8C \xEC\x98\xAC\xEB\x9D\xBC\xEA\xB0\x80\xEC\x9A\x94"); // "10초는 연습용이에요 — 기록은 30초와 60초만 올라가요"
		}
		else if (!(sherbet::auth::enabled() && _sherbet_auth.is_authed()))
		{
			ImGui::TextDisabled("%s", "\xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8\xED\x95\x98\xEB\xA9\xB4 \xEC\x88\x9C\xEC\x9C\x84\xEB\xA5\xBC \xEB\xB3\xBC \xEC\x88\x98 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94"); // "로그인하면 순위를 볼 수 있어요"
		}
		else
		{
			// ⚠️ **자동 조회를 넣지 말 것.** 눌렀을 때만 부른다.
			//    예전엔 "표가 없으면 불러온다" 였는데, 실패하면 그 조건이 계속 참이라
			//    매 프레임 다시 불러왔다 — 스레드 생성 + HTTP 반복으로 오버레이를 켜 둔
			//    동안 화면이 몇 초마다 걸렸다. 수동이면 그 실패 모드가 아예 없고,
			//    홈서버도 탭을 열어 둔 사람 수만큼 얻어맞지 않는다.
			if (_sherbet_aim_net.active())
			{
				ImGui::TextDisabled("%s", "\xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEB\x8A\x94 \xEC\xA4\x91"); // "불러오는 중"
			}
			else if (sherbet::pill_button(ICON_FK_DOWNLOAD "  \xEC\x88\x9C\xEC\x9C\x84 \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEA\xB8\xB0", true)) // "순위 불러오기"
			{
				_sherbet_aim_board_ok = false;
				_sherbet_aim_board_level = static_cast<int>(cur_lv);
				_sherbet_aim_board_duration = static_cast<int>(cur_du);
				_sherbet_aim_board_mode = static_cast<int>(cur_md);
				_sherbet_aim_net.begin_fetch(_sherbet_auth.token(), cur_lv, cur_du, cur_md);
			}

			// 화면에 떠 있는 표가 지금 고른 조합의 것인지 확인한다. 다르면 안 보여준다 —
			// 난이도를 바꿨는데 이전 표가 남아 있으면 남의 순위를 자기 것으로 착각한다.
			const bool board_matches = _sherbet_aim_board_ok
				&& _sherbet_aim_board_level == static_cast<int>(cur_lv)
				&& _sherbet_aim_board_duration == static_cast<int>(cur_du)
				&& _sherbet_aim_board_mode == static_cast<int>(cur_md);

			if (!board_matches && !_sherbet_aim_net.active())
			{
				ImGui::TextDisabled("%s", "\xEC\x9C\x84 \xEB\xB2\x84\xED\x8A\xBC\xEC\x9C\xBC\xEB\xA1\x9C \xEC\x88\x9C\xEC\x9C\x84\xEB\xA5\xBC \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEC\x84\xB8\xEC\x9A\x94"); // "위 버튼으로 순위를 불러오세요"
			}
			else if (board_matches)
			{
				if (_sherbet_aim_board.top.empty())
				{
					// 빈 표를 '없음' 이 아니라 '자리가 비어 있다' 로 보여준다 —
					// 초기 공백이 약점이 아니라 유인이 된다.
					ImGui::TextDisabled("%s", "\xEC\x95\x84\xEC\xA7\x81 \xEC\x95\x84\xEB\xAC\xB4\xEB\x8F\x84 \xEA\xB8\xB0\xEB\xA1\x9D\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 1\xEC\x9C\x84 \xEC\x9E\x90\xEB\xA6\xAC\xEA\xB0\x80 \xEB\xB9\x84\xEC\x96\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94"); // "아직 아무도 기록이 없어요 — 1위 자리가 비어 있어요"
				}
				else
				{
					const float name_x = _imgui_context->Style.WindowPadding.x + 2.6f * ImGui::GetFontSize();
					const float hits_x = name_x + 9.0f * ImGui::GetFontSize();
					const float acc_x = hits_x + 4.2f * ImGui::GetFontSize();

					// 열 이름. 없으면 "62  86%" 가 뭘 뜻하는지 알 길이 없다(실제로 물었다).
					ImGui::TextDisabled("%s", "\xEC\x88\x9C\xEC\x9C\x84"); // "순위"
					ImGui::SameLine(name_x);
					ImGui::TextDisabled("%s", "\xEC\x9D\xB4\xEB\xA6\x84"); // "이름"
					ImGui::SameLine(hits_x);
					ImGui::TextDisabled("%s", "\xEB\xAA\x85\xEC\xA4\x91"); // "명중"
					ImGui::SameLine(acc_x);
					ImGui::TextDisabled("%s", "\xEC\xA0\x95\xED\x99\x95\xEB\x8F\x84"); // "정확도"
					ImGui::Separator();

					for (const aim::board_row &r : _sherbet_aim_board.top)
					{
						ImGui::Text("%d", r.rank);
						ImGui::SameLine(name_x);
						ImGui::TextUnformatted(r.name.c_str());
						ImGui::SameLine(hits_x);
						ImGui::Text("%d", r.hits);
						ImGui::SameLine(acc_x);
						ImGui::Text("%.0f%%", r.accuracy * 100.0f);
					}
				}
				ImGui::Spacing();
				// 5등 밖도 자기 순위는 안다 — 아무것도 안 보이면 다시 안 한다.
				if (_sherbet_aim_board.my_rank > 0)
					ImGui::Text("%s  %d / %d%s", "\xEB\x82\xB4 \xEC\x88\x9C\xEC\x9C\x84", // "내 순위"
						_sherbet_aim_board.my_rank, _sherbet_aim_board.total, "\xEB\xAA\x85"); // "명"
				else
					ImGui::TextDisabled("%s", "\xEA\xB8\xB0\xEB\xA1\x9D \xEC\x97\x86\xEC\x9D\x8C"); // "기록 없음"
			}
		}

		if (_sherbet_aim_msg_timer > 0.0f && !_sherbet_aim_msg.empty())
			ImGui::TextColored(sherbet::status_color(sherbet::status::warn), "%s", _sherbet_aim_msg.c_str());
		ImGui::Spacing();
	}

	// ── 개인 최고 기록 ───────────────────────────────────────────────────────
	ImGui::Spacing();
	if (ImGui::CollapsingHeader(ICON_FK_TROPHY "  \xEC\xB5\x9C\xEA\xB3\xA0 \xEA\xB8\xB0\xEB\xA1\x9D")) // "최고 기록"
	{
		static const char *const kLvS[aim::kLevelCount] = {
			"\xEC\x89\xAC\xEC\x9B\x80", "\xEB\xB3\xB4\xED\x86\xB5", "\xEC\x96\xB4\xEB\xA0\xA4\xEC\x9B\x80", "\xED\x97\xAC" };
		static const char *const kDuS[aim::kDurationCount] = { "10\xEC\xB4\x88", "30\xEC\xB4\x88", "60\xEC\xB4\x88" };
		// 지금 고른 방식의 기록만 보여준다. 자유·수평을 한 표에 섞으면 어느 쪽 기록인지
		// 알 수 없고, 수평이 더 쉬워서 늘 그쪽이 커 보인다.
		const int mi = ImClamp(_sherbet_aim_mode, 0, aim::kModeCount - 1);
		const float col = _imgui_context->Style.WindowPadding.x + 5.0f * ImGui::GetFontSize();
		for (int li = 0; li < aim::kLevelCount; ++li)
		{
			ImGui::TextUnformatted(kLvS[li]);
			for (int di = 0; di < aim::kDurationCount; ++di)
			{
				ImGui::SameLine(col + di * 5.0f * ImGui::GetFontSize());
				if (_sherbet_aim_best[li][di][mi] > 0)
					ImGui::Text("%s %d", kDuS[di], _sherbet_aim_best[li][di][mi]);
				else
					ImGui::TextDisabled("%s -", kDuS[di]);
			}
		}
		ImGui::Spacing();
	}

	// ── 손에 맞추기 ──────────────────────────────────────────────────────────
	if (ImGui::CollapsingHeader(ICON_FK_SLIDERS "  \xEC\x86\x90\xEC\x97\x90 \xEB\xA7\x9E\xEC\xB6\x94\xEA\xB8\xB0")) // "손에 맞추기"
	{
		// ⚠️ "값을 조절하세요" 한 줄로는 **어떻게 맞는지 알 방법이 없다.** 사용자가 실제로
		//    물었다. 판정 기준(배경에 붙어 흐르는가)과 방향(올릴까 내릴까)을 같이 준다.
		ImGui::PushTextWrapPos();
		ImGui::TextDisabled("%s", "\xED\x8C\x90\xEC\x9D\x84 \xEC\x8B\x9C\xEC\x9E\x91\xED\x95\x98\xEA\xB3\xA0 \xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4\xEB\xA5\xBC \xEC\xA2\x8C\xEC\x9A\xB0\xEB\xA1\x9C \xEC\xB2\x9C\xEC\xB2\x9C\xED\x9E\x88 \xEC\x93\xB8\xEC\x96\xB4 \xEB\xB3\xB4\xEC\x84\xB8\xEC\x9A\x94. \xED\x91\x9C\xEC\xA0\x81\xEC\x9D\xB4 \xEA\xB1\xB4\xEB\xAC\xBC\xEC\x9D\xB4\xEB\x82\x98 \xEB\x82\x98\xEB\xAC\xB4 \xEA\xB0\x99\xEC\x9D\x80 \xEB\xB0\xB0\xEA\xB2\xBD\xEC\x97\x90 \xEB\xB6\x99\xEC\x96\xB4 \xEA\xB0\x99\xEC\x9D\xB4 \xED\x9D\x90\xEB\xA5\xB4\xEB\xA9\xB4 \xEB\xA7\x9E\xEB\x8A\x94 \xEA\xB0\x92\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94."); // "판을 시작하고 마우스를 좌우로 천천히 쓸어 보세요. …배경에 붙어 같이 흐르면 맞는 값이에요."
		ImGui::TextDisabled("%s", "\xED\x91\x9C\xEC\xA0\x81\xEC\x9D\xB4 \xEB\xB0\xB0\xEA\xB2\xBD\xEB\xB3\xB4\xEB\x8B\xA4 \xEB\x8D\x9C \xED\x9D\x90\xEB\xA5\xB4\xEB\xA9\xB4(\xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4\xEB\xA5\xBC \xEB\x94\xB0\xEB\x9D\xBC\xEC\x98\xA4\xEB\xA9\xB4) \xEA\xB0\x92\xEC\x9D\x84 \xEC\x98\xAC\xEB\xA6\xAC\xEA\xB3\xA0, \xEB\x8D\x94 \xED\x9D\x90\xEB\xA5\xB4\xEB\xA9\xB4(\xEC\x95\x9E\xEC\xA7\x88\xEB\x9F\xAC \xEB\x8B\xAC\xEC\x95\x84\xEB\x82\x98\xEB\xA9\xB4) \xEB\x82\xB4\xEB\xA6\xAC\xEC\x84\xB8\xEC\x9A\x94."); // "덜 흐르면 올리고, 더 흐르면 내리세요"
		ImGui::TextDisabled("%s", "\xED\x95\x9C \xEB\xB2\x88 \xEB\xA7\x9E\xEC\xB6\x94\xEB\xA9\xB4 \xEC\xA0\x80\xEC\x9E\xA5\xEB\x8F\xBC\xEC\x9A\x94."); // "한 번 맞추면 저장돼요."
		ImGui::PopTextWrapPos();
		ImGui::Spacing();
		if (ImGui::SliderFloat("\xEB\xA7\x88\xEC\x9A\xB0\xEC\x8A\xA4 1\xEC\xB9\xB4\xEC\x9A\xB4\xED\x8A\xB8\xEB\x8B\xB9 \xED\x9A\x8C\xEC\xA0\x84(\xEB\x8F\x84)##aimdpc", // "마우스 1카운트당 회전(도)"
				&_sherbet_aim_dpc, 0.002f, 0.200f, "%.4f", ImGuiSliderFlags_AlwaysClamp))
			save_config();
		if (ImGui::SliderFloat("\xEC\x8B\x9C\xEC\x95\xBC\xEA\xB0\x81(FOV)##aimfov", // "시야각(FOV)"
				&_sherbet_aim_fov, 40.0f, 120.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp))
			save_config();
		sherbet_hint("\xEA\xB2\x8C\xEC\x9E\x84 \xEC\x84\xA4\xEC\xA0\x95\xEC\x9D\x98 \xEC\x8B\x9C\xEC\x95\xBC\xEA\xB0\x81\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94. \xED\x99\x94\xEB\xA9\xB4 \xEA\xB0\x80\xEC\x9E\xA5\xEC\x9E\x90\xEB\xA6\xAC \xED\x91\x9C\xEC\xA0\x81\xEC\x97\x90\xEB\xA7\x8C \xEC\x98\x81\xED\x96\xA5\xEC\x9D\xB4 \xEC\x9E\x88\xEC\x96\xB4\xEC\x9A\x94 \xE2\x80\x94 \xEA\xB0\x80\xEC\x9E\xA5\xEC\x9E\x90\xEB\xA6\xAC\xEB\xA7\x8C \xEC\x9C\xA0\xEB\x8F\x85 \xEC\x95\x88 \xEB\xA7\x9E\xEC\x9D\x84 \xEB\x95\x8C \xEC\xA1\xB0\xEC\xA0\x88\xED\x95\x98\xEC\x84\xB8\xEC\x9A\x94."); // FOV 설명
		ImGui::Spacing();
	}
}

// SHERBET: "내 전용 불러오기" 버튼 — 「마켓」 세 세그먼트와 「홈」 프리셋 줄 공용.
// 페치 중이면 클릭을 막고 로딩 표시로 바꿔, 되는지 안 되는지 헷갈려 연타하는 것을 방지한다.
// (원래 draw_gui_market 의 지역 람다였다. 「홈」 에서도 같은 버튼이 필요해져 멤버로 올렸다 —
//  복사하면 두 곳의 로딩/완료 표시가 언젠가 어긋난다.)
void reshade::runtime::draw_sherbet_fetch_button()
{
	if (!(sherbet::auth::enabled() && _sherbet_auth.is_authed()))
		return;
	if (_sherbet_auth.content_active())
	{
		const int dots = 1 + static_cast<int>(ImGui::GetTime() * 2.0) % 3; // 1~3, 애니메이션용
		char buf[64];
		snprintf(buf, sizeof(buf), ICON_FK_DOWNLOAD "  \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEB\x8A\x94 \xEC\xA4\x91%.*s", dots, "..."); // "불러오는 중"
		ImGui::BeginDisabled();
		sherbet::pill_button(buf, true);
		ImGui::EndDisabled();
	}
	else if (sherbet::pill_button(ICON_FK_DOWNLOAD "  \xEB\x82\xB4 \xEC\xA0\x84\xEC\x9A\xA9 \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEA\xB8\xB0", true)) // "내 전용 불러오기"
		_sherbet_auth.begin_fetch_content();
	// 완료 배너(마지막 1초 페이드) — 되는지 안 되는지 헷갈리지 않게 명확히 표시
	if (!_sherbet_auth.content_active() && _sherbet_content_done_timer > 0.0f)
	{
		const float a = ImMin(1.0f, _sherbet_content_done_timer);
		ImVec4 fetch_col = sherbet::status_color(sherbet::status::good); // 테마 명도에 맞는 초록
		fetch_col.w = a;                                                // 마지막 1초 페이드
		ImGui::TextColored(fetch_col, ICON_FK_OK "  \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEA\xB8\xB0 \xEC\x99\x84\xEB\xA3\x8C\x21"); // "불러오기 완료!"
	}
	// SHERBET: 서버에 못 닿았으면 이유 한 줄(인터넷 문제 / 서버 점검 — sherbet_netdiag.hpp). 예전엔 아무 말도 없었다.
	if (const std::string fetch_err = _sherbet_auth.content_error(); !fetch_err.empty() && !_sherbet_auth.content_active())
		ImGui::TextColored(sherbet::status_color(sherbet::status::warn), ICON_FK_WARNING "  %s", fetch_err.c_str());
	ImGui::Spacing();
}

// SHERBET: 홈 맨 위 "<기능>을 구매했는데 꺼져 있어요 [켜기] [괜찮아요]"(티켓 A15, 13건).
// ⚠️ 대신 켜지 않는다 — 켜는 것은 [켜기] 클릭뿐. [괜찮아요] 는 기능마다 설정(SHERBET/OffNoticeDismissed)에 남긴다.
// 큰 스위치 하나로 켜고 끄는 유료 기능만 대상이다: 한글 키밀림 방지(imefix)·커스텀 사진 배경(custompicture).
// (스프레이 트레이너는 스위치가 둘이라 "꺼져 있다" 가 한 뜻이 아니고, 에임 랩·최적화·사이드공지는 스위치가 없다.)
void reshade::runtime::draw_sherbet_off_notice()
{
	// 역할을 모르는 빌드(온라인 인증 꺼짐 — 개발·데모)에서는 '샀다' 를 알 수 없다. has_feature 가 늘 참이라 오탐이 된다.
	if (!sherbet::auth::enabled() || !_sherbet_auth.is_authed())
		return;
	std::vector<sherbet::nudge::paid_switch> sw;
	if (const sherbet::paid::feature *const f = sherbet::paid::find("imefix"))
		sw.push_back({ f->id, f->name, sherbet_feature_unlocked(f->id), _sherbet_ime_on });
	if (const sherbet::paid::feature *const f = sherbet::paid::find("custompicture"))
		sw.push_back({ f->id, f->name, sherbet_feature_unlocked(f->id), _sherbet_bg_on });
	const sherbet::nudge::paid_switch *const n = sherbet::nudge::pick_off_notice(sw, _sherbet_off_dismissed);
	if (n == nullptr)
		return;

	sherbet::begin_card("##sherbet_off_notice");
	ImGui::AlignTextToFramePadding();
	ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(sherbet::active_theme().accent), ICON_FK_INFO_CIRCLE "  %s", sherbet::nudge::off_notice_text(n->name).c_str());
	ImGui::SameLine();
	if (sherbet::pill_button("\xEC\xBC\x9C\xEA\xB8\xB0##offnotice", true)) // "켜기"
	{
		if (std::strcmp(n->id, "imefix") == 0)
		{
			_sherbet_ime_on = true;
		}
		else
		{
			// 사진 배경은 켜기만 해서는 고른 사진이 없으면 아무것도 안 바뀐다 — 사진을 고르는 칸(설정 > 꾸미기)으로 데려간다.
			_sherbet_bg_on = true;
			_sherbet_bg_dirty = true;
			if (_sherbet_bg_file.empty())
			{
				_sherbet_tab = 2;
				_sherbet_settings_seg = 2;
			}
		}
		save_config();
	}
	ImGui::SameLine();
	if (sherbet::pill_button("\xEA\xB4\x9C\xEC\xB0\xAE\xEC\x95\x84\xEC\x9A\x94##offnotice", false)) // "괜찮아요"
	{
		_sherbet_off_dismissed = sherbet::nudge::add_id(_sherbet_off_dismissed, n->id);
		save_config();
	}
	sherbet::end_card();
}

// SHERBET: 배경 보기 탭 — 카드 없이 배경만. 배경 자체는 창 배경 그리기(draw_gui)가 이 탭일 때
// 투명도·어둡게를 무시하고 그린다. 여기는 아래쪽 얇은 띠 하나: 파일 이름 + [이전]/[다음].
void reshade::runtime::draw_gui_bgview()
{
	const float frame_h = ImGui::GetFrameHeight();
	const float strip_h = frame_h + 14.0f;
	const float gap = 8.0f;

	// 띠를 내용 영역 맨 아래에 붙인다.
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImMax(0.0f, ImGui::GetContentRegionAvail().y - strip_h - gap));
	const ImVec2 p0 = ImGui::GetCursorScreenPos();
	const float w = ImGui::GetContentRegionAvail().x;
	ImDrawList *const dl = ImGui::GetWindowDrawList();
	dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + strip_h), IM_COL32(12, 12, 16, 170), strip_h * 0.5f); // 어떤 그림 위에서도 읽히는 중립 다크

	const char *const prev_lbl = "\xEC\x9D\xB4\xEC\xA0\x84##bgview"; // "이전"
	const char *const next_lbl = "\xEB\x8B\xA4\xEC\x9D\x8C##bgview"; // "다음"
	const float bw_prev = ImGui::CalcTextSize(prev_lbl, nullptr, true).x + sherbet::pill_padding.x * 2.0f;
	const float bw_next = ImGui::CalcTextSize(next_lbl, nullptr, true).x + sherbet::pill_padding.x * 2.0f;
	const float spacing = _imgui_context->Style.ItemSpacing.x;
	const float buttons_w = bw_prev + spacing + bw_next;
	const float pad_x = strip_h * 0.5f;

	// 파일 이름(읽는 중·읽기 실패면 그 말을 붙인다). 길면 말줄임.
	std::string name = _sherbet_bg_file;
	if (_sherbet_bg_load == 2)
		name += "  \xC2\xB7  \xEC\x9D\xB4 \xEC\x82\xAC\xEC\xA7\x84\xEC\x9D\x84 \xEC\x9D\xBD\xEC\xA7\x80 \xEB\xAA\xBB\xED\x96\x88\xEC\x96\xB4\xEC\x9A\x94"; // " · 이 사진을 읽지 못했어요"
	else if (_sherbet_bg_srv == 0)
		name += "  \xC2\xB7  \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEB\x8A\x94 \xEC\xA4\x91\xEC\x9D\xB4\xEC\x97\x90\xEC\x9A\x94"; // " · 불러오는 중이에요"
	const std::string shown = sherbet_ellipsize(name.c_str(), ImMax(40.0f, w - buttons_w - pad_x * 2.0f - spacing * 2.0f));
	ImGui::SetCursorScreenPos(ImVec2(p0.x + pad_x, p0.y + (strip_h - frame_h) * 0.5f));
	ImGui::AlignTextToFramePadding();
	ImGui::TextColored(ImVec4(1.0f, 1.0f, 1.0f, 0.92f), "%s", shown.c_str());

	int dir = 0;
	ImGui::SetCursorScreenPos(ImVec2(p0.x + w - pad_x - buttons_w, p0.y + (strip_h - frame_h) * 0.5f));
	if (sherbet::pill_button(prev_lbl, false))
		dir = -1;
	ImGui::SameLine();
	if (sherbet::pill_button(next_lbl, false))
		dir = +1;

	if (dir != 0)
	{
		// 누를 때만 폴더를 훑는다(매 프레임 디스크를 뒤지지 않는다). 판정은 설정 탭 목록과 같은 is_image_ext.
		std::vector<std::string> files;
		const std::filesystem::path bg_dir = _config_path.parent_path() / L"Sherbet-Backgrounds";
		std::error_code ec;
		for (std::filesystem::directory_iterator it(bg_dir, ec), end; it != end; it.increment(ec))
		{
			if (!it->is_regular_file(ec))
				continue;
			std::string e = it->path().extension().u8string();
			std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (sherbet::bgview::is_image_ext(e))
				files.push_back(it->path().filename().u8string());
		}
		const std::string next = sherbet::bgview::step(files, _sherbet_bg_file, dir);
		if (!next.empty() && next != _sherbet_bg_file)
		{
			_sherbet_bg_file = next;
			_sherbet_bg_dirty = true; // 다음 프레임 창 배경 그리기가 새로 읽는다(GIF 면 풀어 둔 것을 놓고 새로 푼다)
			save_config();
		}
	}
}

// SHERBET: 프리셋 전환 공용 경로.
//
// ⚠️ set_current_preset_path() 만 부르면 **전환은 되는데 화면에 아무 일도 안 일어난다.**
//    「홈」 탭 프리셋 바의 전환 경로(draw_gui_home 의 reload_preset 블록)는 그 뒤에
//    스플래시와 전환 상태를 같이 세운다. 마켓 카드는 그걸 빠뜨려서, 적용해도 바뀐 티가
//    안 났다 — 프리셋 마켓이 안 쓰이던 이유 중 하나다. 두 호출부가 이 함수만 쓰게 한다.
void reshade::runtime::sherbet_apply_preset(const std::filesystem::path &preset_path)
{
	// 저장 → 경로 교체 → load_current_preset 까지는 여기가 다 한다.
	set_current_preset_path(preset_path.u8string().c_str());

	// 여기부터가 시각 피드백. 순서도 홈의 reload_preset 블록과 같다(로드 뒤에 세운다).
	_show_splash = true;
	_preset_is_modified = false;
	_last_preset_switching_time = _last_present_time;
	_is_in_preset_transition = true;
}

// SHERBET: 「홈」 탭 최상단 프리셋 줄.
//
// 왜 있는가: 홈만 쓰는 사람에게는 프리셋이라는 개념이 보이지 않았다. 홈 맨 위 프리셋 바는
// 스톡 리쉐이드 UI 라 **파일명**만 뜨고, 서버가 내려준 Sherbet-Presets 의 존재를 모른다.
// 그래서 다들 아래 이펙트 목록을 하나씩 켜고 껐다 — 「마켓」 탭까지 갈 이유가 없었다.
//
// 마켓과 **같은 소스**(sherbet::content_presets())와 **같은 상태 판정**(_current_preset_path
// 비교)을 쓴다. 그래서 한쪽에서 바꾸면 다른 쪽이 저절로 따라온다 — 동기화 코드가 따로 없다.
//
// 잠긴(안 산) 프리셋은 여기 진열하지 않는다. 판매 노출은 「마켓」 탭이 맡는다.
void reshade::runtime::draw_sherbet_preset_bar()
{
	const std::vector<sherbet::content_item> &presets = sherbet::content_presets();

	// 살 수 있는 것 말고 **지금 쓸 수 있는 것**만 센다. basename 규칙은 마켓·다운로드 워커와
	// 동일해야 카드가 실제 파일을 가리킨다(sherbet::safe_basename).
	std::size_t usable = 0;
	for (const sherbet::content_item &it : presets)
		if (it.unlocked && !sherbet::safe_basename(it.filename).empty())
			++usable;

	const bool can_fetch = sherbet::auth::enabled() && _sherbet_auth.is_authed();

	// 쓸 것도 없고 불러올 수단도 없으면 줄 자체를 띄우지 않는다 — 빈 카드는 소음이다.
	// (오프라인 빌드나 로그인 전에는 홈이 예전 그대로 보인다.)
	if (usable == 0 && !can_fetch)
		return;

	sherbet::begin_card("##sherbet_preset_bar");

	ImGui::TextUnformatted(ICON_FK_MAGIC "  \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B \xE2\x80\x94 \xED\x95\x9C \xEB\xB2\x88\xEC\x97\x90 \xEB\xB0\x94\xEA\xBE\xB8\xEA\xB8\xB0"); // "프리셋 — 한 번에 바꾸기"
	ImGui::TextDisabled("%s", "\xEC\x95\x84\xEB\x9E\x98 \xEC\x9D\xB4\xED\x8E\x99\xED\x8A\xB8\xEB\xA5\xBC \xED\x95\x98\xEB\x82\x98\xEC\x94\xA9 \xEC\xBC\x9C\xEC\xA7\x80 \xEC\x95\x8A\xEC\x95\x84\xEB\x8F\x84, \xEC\x97\xAC\xEA\xB8\xB0\xEC\x84\x9C \xEA\xB3\xA0\xEB\xA5\xB4\xEB\xA9\xB4 \xED\x95\x9C \xEC\x84\xB8\xED\x8A\xB8\xEA\xB0\x80 \xED\x86\xB5\xEC\xA7\xB8\xEB\xA1\x9C \xEB\xB0\x94\xEB\x80\x8C\xEC\x96\xB4\xEC\x9A\x94."); // "아래 이펙트를 하나씩 켜지 않아도, 여기서 고르면 한 세트가 통째로 바뀌어요."
	ImGui::Spacing();

	if (usable == 0)
	{
		ImGui::TextDisabled("%s", "\xEB\xB0\x9B\xEC\x9D\x80 \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94. \xEC\x95\x84\xEB\x9E\x98 '\xEB\x82\xB4 \xEC\xA0\x84\xEC\x9A\xA9 \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEA\xB8\xB0'\xEB\xA5\xBC \xEB\x88\x8C\xEB\x9F\xAC \xEC\xA3\xBC\xEC\x84\xB8\xEC\x9A\x94."); // "받은 프리셋이 없어요. 아래 '내 전용 불러오기'를 눌러 주세요."
		ImGui::Spacing();
		draw_sherbet_fetch_button();
		sherbet::end_card();
		return;
	}

	// 알약 줄바꿈 — ImGui::SameLine 은 창 폭을 모른다. pill_padding 으로 폭을 미리 재서
	// 넘칠 때만 줄을 바꾼다(마켓 세그먼트와 같은 방식, 상수도 같은 것을 쓴다).
	const float avail = ImGui::GetContentRegionAvail().x;
	const float spacing = _imgui_context->Style.ItemSpacing.x;
	float line_w = 0.0f;
	bool first_on_line = true;

	for (std::size_t i = 0; i < presets.size(); ++i)
	{
		const sherbet::content_item &it = presets[i];
		if (!it.unlocked)
			continue; // 잠긴 것은 「마켓」 탭에서만 진열한다
		const std::string base = sherbet::safe_basename(it.filename);
		if (base.empty())
			continue;

		const std::filesystem::path preset_path = _config_path.parent_path() / L"Sherbet-Presets" /
			std::filesystem::u8path(base);
		const bool active = _current_preset_path == preset_path;

		// 지금 쓰는 것에는 체크 표시를 붙인다 — 알약 색만으로는 "선택됨" 이 안 읽힌다.
		std::string label;
		if (active)
			label = ICON_FK_OK "  ";
		label += it.display_name;

		const float w = ImGui::CalcTextSize(label.c_str()).x + sherbet::pill_padding.x * 2.0f;

		if (!first_on_line && line_w + spacing + w > avail)
		{
			line_w = 0.0f;
			first_on_line = true;
		}
		if (!first_on_line)
		{
			ImGui::SameLine();
			line_w += spacing;
		}

		ImGui::PushID((int)i);
		if (sherbet::pill_button(label.c_str(), active) && !active)
			sherbet_apply_preset(preset_path);
		ImGui::PopID();

		line_w += w;
		first_on_line = false;
	}

	ImGui::Spacing();
	draw_sherbet_fetch_button();

	sherbet::end_card();
}

void reshade::runtime::draw_gui_market()
{
	ImGui::PushFont(_sherbet_title_font, _imgui_context->Style.FontSizeBase * 1.6f);
	ImGui::TextUnformatted(ICON_FK_SHOPPING_CART "  \xEB\xA7\x88\xEC\xBC\x93"); // "마켓" — 에임/최적화 탭과 표기 통일
	ImGui::PopFont();
	ImGui::Spacing();

	// 세그먼트: 테마 마켓 / 프리셋 마켓 / 조준점 마켓
	// ⚠️ 세그먼트 번호는 「에임」 탭의 「마켓에서 조준점 고르기」 버튼이 직접 세팅하므로
	//    (_sherbet_market_seg = 2) 번호를 재배치하지 않는다.
	int &seg = _sherbet_market_seg;
	if (sherbet::pill_button("\xED\x85\x8C\xEB\xA7\x88 \xEB\xA7\x88\xEC\xBC\x93", seg == 0)) seg = 0; // "테마 마켓"
	ImGui::SameLine();
	if (sherbet::pill_button("\xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B \xEB\xA7\x88\xEC\xBC\x93", seg == 1)) seg = 1; // "프리셋 마켓"
	ImGui::SameLine();
	if (sherbet::pill_button("\xEC\xA1\xB0\xEC\xA4\x80\xEC\xA0\x90 \xEB\xA7\x88\xEC\xBC\x93", seg == 2)) seg = 2; // "조준점 마켓"
	ImGui::Spacing();

	if (seg == 0)
	{
		ImGui::TextUnformatted("\xEC\x98\xA4\xEB\xB2\x84\xEB\xA0\x88\xEC\x9D\xB4 \xED\x85\x8C\xEB\xA7\x88. \xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x9C \xED\x85\x8C\xEB\xA7\x88\xEB\x8A\x94 \xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8 \xED\x9B\x84 \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEC\x84\xB8\xEC\x9A\x94."); // "오버레이 테마. 구매한 테마는 디스코드 로그인 후 불러오세요."
		ImGui::Spacing();

		draw_sherbet_fetch_button(); // /content/me 페치(비동기) — 로딩 중이면 클릭 막힘

		// 커스텀 사진 배경 구매자 안내 — 불러온 뒤 '설정' 탭에서 사진을 지정한다는 것을 알려줌
		if (sherbet::has_feature("custompicture"))
		{
			ImGui::TextWrapped("%s", ICON_FK_OK "  \xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80 \xEC\x82\xAC\xEC\xA7\x84 \xEB\xB0\xB0\xEA\xB2\xBD\xEC\x9D\x80 '\xEC\x84\xA4\xEC\xA0\x95' \xED\x83\xAD > \xEC\xBB\xA4\xEC\x8A\xA4\xED\x85\x80 \xEB\xB0\xB0\xEA\xB2\xBD\xEC\x97\x90\xEC\x84\x9C \xEC\xA7\x80\xEC\xA0\x95\xED\x95\x98\xEC\x84\xB8\xEC\x9A\x94"); // "커스텀 사진 배경은 '설정' 탭 > 커스텀 배경에서 지정하세요"
			ImGui::Spacing();
		}

		const std::vector<const sherbet::theme *> snapshot = sherbet::themes_snapshot();
		// 테마가 서른 개를 넘는데 한 줄에 하나씩 놓여 한참 내려야 했다 → 격자로 놓고, 카드 전체를 누르면 적용된다.
		const sherbet::theme &cur = sherbet::active_theme();
		const float fs = ImGui::GetFontSize(), gap = _imgui_context->Style.ItemSpacing.x, pad = 10.0f;
		const float avail_w = ImGui::GetContentRegionAvail().x;
		const int cols = ImClamp(static_cast<int>((avail_w + gap) / (fs * 11.0f + gap)), 1, 4);
		const float card_w = ImTrunc((avail_w - gap * (cols - 1)) / cols);
		const float swatch_h = ImTrunc(fs * 2.4f);
		const float card_h = swatch_h + pad * 2.0f + ImGui::GetTextLineHeight() * 2.0f + 4.0f;
		for (std::size_t i = 0; i < snapshot.size(); ++i)
		{
			const sherbet::theme &th = *snapshot[i];
			const bool unlocked = sherbet::is_unlocked(th.id);
			const bool active = std::strcmp(th.id, sherbet::active_theme_id()) == 0;
			ImGui::PushID((int)i);
			if (i % cols != 0)
				ImGui::SameLine(0.0f, gap);
			const ImVec2 p = ImGui::GetCursorScreenPos(), q(p.x + card_w, p.y + card_h);
			if (ImGui::InvisibleButton("##theme_card", ImVec2(card_w, card_h)) && unlocked && !active)
			{ sherbet::set_active_theme(th.id); save_config(); }
			const float hov = sherbet::animate(ImGui::GetItemID(), ImGui::IsItemHovered() && unlocked && !active, 18.0f);
			const float sel = sherbet::animate(ImGui::GetItemID() ^ 0x9E3779B9, active, 12.0f);

			ImDrawList *dl = ImGui::GetWindowDrawList();
			dl->AddRectFilled(p, q, cur.panel, 14.0f);
			// 색 띠: 그 테마의 바탕색 → 강조색. 카드의 둥근 윗모서리를 따라가도록 둥근 사각형을 그린 뒤 색만 입힌다.
			const int vtx0 = dl->VtxBuffer.Size;
			dl->AddRectFilled(ImVec2(p.x + 1.0f, p.y + 1.0f), ImVec2(q.x - 1.0f, p.y + swatch_h), IM_COL32_WHITE, 13.0f, ImDrawFlags_RoundCornersTop);
			ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, vtx0, dl->VtxBuffer.Size, p, ImVec2(q.x, p.y), th.bg1, th.accent);
			if (!unlocked) // 잠긴 테마는 색 띠를 눌러 둔다
				dl->AddRectFilled(ImVec2(p.x + 1.0f, p.y + 1.0f), ImVec2(q.x - 1.0f, p.y + swatch_h), IM_COL32(0, 0, 0, 120), 13.0f, ImDrawFlags_RoundCornersTop);
			dl->AddRect(p, q, cur.border, 14.0f, 0, 1.0f);
			if (hov > 0.0f)
				dl->AddRect(p, q, sherbet::with_alpha(cur.text, static_cast<ImU32>(90 * hov)), 14.0f, 0, 1.0f);
			if (sel > 0.0f) // 쓰는 중인 테마는 강조색 테두리
				dl->AddRect(p, q, sherbet::with_alpha(cur.accent, static_cast<ImU32>(255 * sel)), 14.0f, 0, 2.0f);

			const ImVec2 tp(p.x + pad, p.y + swatch_h + pad);
			dl->AddText(tp, cur.text, sherbet_ellipsize(th.display_name, card_w - pad * 2.0f).c_str());
			const ImVec2 sp(tp.x, tp.y + ImGui::GetTextLineHeight() + 4.0f);
			if (active)
				dl->AddText(sp, cur.accent, ICON_FK_OK " \xEC\x82\xAC\xEC\x9A\xA9 \xEC\xA4\x91"); // "사용 중"
			else if (unlocked)
				dl->AddText(sp, ImGui::GetColorU32(ImLerp(ImGui::ColorConvertU32ToFloat4(cur.text_dim), ImGui::ColorConvertU32ToFloat4(cur.text), hov)), "\xEB\x88\x8C\xEB\x9F\xAC\xEC\x84\x9C \xEC\xA0\x81\xEC\x9A\xA9"); // "눌러서 적용"
			else
				dl->AddText(sp, cur.text_dim, ICON_FK_LOCK " \xEC\x9E\xA0\xEA\xB9\x80"); // "잠김"
			ImGui::PopID();
		}
	}
	else if (seg == 2)
	{
		// 조준점 마켓 — 항목이 공유 코드 한 줄이라 파일 다운로드가 없다.
		// 페치 버튼은 여기서도 같은 것을 쓴다(/content/me 하나로 테마·프리셋·조준점이 전부 온다).
		draw_sherbet_fetch_button();
		draw_gui_crosshair_market();
	}
	else
	{
		// 프리셋 마켓 — 서버가 내려준 "내 전용 프리셋"(디스코드 역할 기반)
		ImGui::TextUnformatted("\xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C \xEB\xA1\x9C\xEA\xB7\xB8\xEC\x9D\xB8 \xED\x9B\x84 '\xEB\x82\xB4 \xEC\xA0\x84\xEC\x9A\xA9 \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEA\xB8\xB0'\xEB\xA1\x9C \xEB\xB0\x9B\xEC\x95\x84\xEC\x9A\x94."); // "디스코드 로그인 후 '내 전용 불러오기'로 받아요."
		ImGui::Spacing();

		draw_sherbet_fetch_button(); // /content/me 페치(비동기) — 로딩 중이면 클릭 막힘

		const std::vector<sherbet::content_item> &presets = sherbet::content_presets();
		if (presets.empty())
		{
			sherbet::begin_card("##preset_empty");
			ImGui::TextWrapped("\xEB\xB0\x9B\xEC\x9D\x80 \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94. \xEA\xB6\x8C\xED\x95\x9C\xEC\x9D\xB4 \xEC\x9E\x88\xEC\x9C\xBC\xEB\xA9\xB4 \xEC\x9C\x84 \xEB\xB2\x84\xED\x8A\xBC\xEC\x9C\xBC\xEB\xA1\x9C \xEB\xB6\x88\xEB\x9F\xAC\xEC\x98\xA4\xEC\x84\xB8\xEC\x9A\x94."); // "받은 프리셋이 없어요. 권한이 있으면 위 버튼으로 불러오세요."
			sherbet::end_card();
		}
		for (std::size_t i = 0; i < presets.size(); ++i)
		{
			const sherbet::content_item &it = presets[i];
			ImGui::PushID((int)i);
			sherbet::begin_card("##preset_card");
			ImGui::Text("%s", it.display_name.c_str());

			// ⚠️ 잠긴 상품도 **진열한다.** 예전엔 서버가 권한 있는 것만 내려보내서, 안 산 사람
			//    화면에는 그 상품이 아예 존재하지 않았다 — 팔고 있는 물건을 아무도 몰랐다.
			//    잠긴 항목은 서버가 id(다운로드 키)를 빼고 보내므로 파일은 여전히 못 받는다.
			if (!it.unlocked)
			{
				// (sherbet_draw_lock_footer 의 kLockBuy 는 그 함수의 지역 static 이라 여기서 못 쓴다.
				//  같은 문구를 쓰되 문자열은 이 자리에 둔다.)
				ImGui::TextDisabled("%s", ICON_FK_LOCK "  \xEC\x9E\xA0\xEA\xB9\x80"); // "잠김"
				ImGui::TextLinkOpenURL(ICON_FK_SHOPPING_CART "  " "\xEB\x94\x94\xEC\x8A\xA4\xEC\xBD\x94\xEB\x93\x9C\xEC\x97\x90\xEC\x84\x9C \xEA\xB5\xAC\xEB\xA7\xA4\xED\x95\x98\xEA\xB8\xB0", SHERBET_DISCORD_URL); // "디스코드에서 구매하기"
			}
			else
			{
				// 다운로드 경로와 동일하게 basename 만 사용(경로탈출/서브경로 파일명 거부).
				// 워커는 safe_basename 으로 기록하므로 UI 도 같은 규칙이어야 카드가 실제 파일을 가리킨다.
				const std::string base = sherbet::safe_basename(it.filename);
				if (!base.empty())
				{
					const std::filesystem::path preset_path = _config_path.parent_path() / L"Sherbet-Presets" /
						std::filesystem::u8path(base);
					const bool active = _current_preset_path == preset_path;
					if (active)
						ImGui::TextDisabled("%s", ICON_FK_OK " \xEC\x82\xAC\xEC\x9A\xA9 \xEC\xA4\x91"); // "사용 중"
					else if (sherbet::pill_button(ICON_FK_OK "  \xEC\xA0\x81\xEC\x9A\xA9", false)) // "적용"
						sherbet_apply_preset(preset_path); // 「홈」 프리셋 줄과 같은 경로(전환 + 시각 피드백)
				}
			}
			sherbet::end_card();
			ImGui::PopID();
		}
	}
}
#if RESHADE_ADDON
void reshade::runtime::draw_gui_addons()
{
	ini_file &config = global_config();

#if RESHADE_ADDON == 1
	if (!addon_enabled)
	{
		ImGui::PushTextWrapPos();
		ImGui::TextColored(COLOR_YELLOW, _("High network activity discovered.\nAll add-ons are disabled to prevent exploitation."));
		ImGui::PopTextWrapPos();
		return;
	}

	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(_("This build of ReShade has only limited add-on functionality."));
#else
	std::filesystem::path addon_search_path = L".\\";
	config.get("ADDON", "AddonPath", addon_search_path);
	if (imgui::directory_input_box(_("Add-on search path"), addon_search_path, _file_selection_path))
		config.set("ADDON", "AddonPath", addon_search_path);
#endif

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	imgui::search_input_box(_addons_filter, sizeof(_addons_filter));

	ImGui::Spacing();

	if (!addon_all_loaded)
	{
		ImGui::PushTextWrapPos();
#if RESHADE_ADDON == 1
		ImGui::TextColored(COLOR_YELLOW, _("Some add-ons were not loaded because this build of ReShade has only limited add-on functionality."));
#else
		ImGui::PushStyleColor(ImGuiCol_Text, COLOR_RED);
		ImGui::TextUnformatted(_("There were errors loading some add-ons."));
		ImGui::TextUnformatted(_("Check the log for more details."));
		ImGui::PopStyleColor();
#endif
		ImGui::PopTextWrapPos();
		ImGui::Spacing();
	}

	if (ImGui::BeginChild("##addons", ImVec2(0, -(ImGui::GetFrameHeightWithSpacing() + _imgui_context->Style.ItemSpacing.y)), ImGuiChildFlags_NavFlattened))
	{
		std::vector<std::string> disabled_addons;
		config.get("ADDON", "DisabledAddons", disabled_addons);
		std::vector<std::string> collapsed_or_expanded_addons;
		config.get("ADDON", "OverlayCollapsed", collapsed_or_expanded_addons);

		const float child_window_width = ImGui::GetContentRegionAvail().x;

		for (addon_info &info : addon_loaded_info)
		{
			if (!string_contains(info.name, _addons_filter))
				continue;

			ImGui::BeginChild(info.name.c_str(), ImVec2(child_window_width, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar);

			const bool builtin = !info.external && info.file.empty();
			const std::string unique_name = builtin ? info.name : info.name + '@' + info.file;

			const auto collapsed_it = std::find(collapsed_or_expanded_addons.begin(), collapsed_or_expanded_addons.end(), unique_name);

			bool open = ImGui::GetStateStorage()->GetBool(ImGui::GetID("##addon_open"), builtin ? collapsed_it == collapsed_or_expanded_addons.end() : collapsed_it != collapsed_or_expanded_addons.end());
			if (ImGui::ArrowButton("##addon_open", open ? ImGuiDir_Down : ImGuiDir_Right))
			{
				ImGui::GetStateStorage()->SetBool(ImGui::GetID("##addon_open"), open = !open);

				if (builtin ? open : !open)
				{
					if (collapsed_it != collapsed_or_expanded_addons.end())
						collapsed_or_expanded_addons.erase(collapsed_it);
				}
				else
				{
					if (collapsed_it == collapsed_or_expanded_addons.end())
						collapsed_or_expanded_addons.push_back(unique_name);
				}

				config.set("ADDON", "OverlayCollapsed", collapsed_or_expanded_addons);
			}

			ImGui::SameLine();

			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(info.handle != nullptr ? ImGuiCol_Text : ImGuiCol_TextDisabled));

			const auto disabled_it = std::find_if(disabled_addons.begin(), disabled_addons.end(),
				[&info](const std::string_view addon_name) {
					const size_t at_pos = addon_name.find('@');
					if (at_pos == std::string_view::npos)
						return addon_name == info.name;
					return (at_pos == 0 || addon_name.substr(0, at_pos) == info.name) && addon_name.substr(at_pos + 1) == info.file;
				});

			bool enabled = (disabled_it == disabled_addons.end());
			if (ImGui::Checkbox(info.name.c_str(), &enabled))
			{
				if (enabled)
					disabled_addons.erase(disabled_it);
				else
					disabled_addons.push_back(unique_name);

				config.set("ADDON", "DisabledAddons", disabled_addons);
			}

			ImGui::PopStyleColor();

			if (enabled == (info.handle == nullptr))
			{
				ImGui::SameLine();
				ImGui::TextUnformatted(enabled ? _("(will be enabled on next application restart)") : _("(will be disabled on next application restart)"));
			}

			if (open)
			{
				ImGui::Spacing();
				ImGui::BeginGroup();

				if (!builtin)
					ImGui::Text(_("File:"));
				if (!info.author.empty())
					ImGui::Text(_("Author:"));
				if (info.version.value)
					ImGui::Text(_("Version:"));
				if (!info.description.empty())
					ImGui::Text(_("Description:"));
				if (!info.website_url.empty())
					ImGui::Text(_("Website:"));
				if (!info.issues_url.empty())
					ImGui::Text(_("Issues:"));

				ImGui::EndGroup();
				ImGui::SameLine(ImGui::GetWindowWidth() * 0.25f);
				ImGui::BeginGroup();

				if (!builtin)
					ImGui::TextUnformatted(info.file.c_str(), info.file.c_str() + info.file.size());
				if (!info.author.empty())
					ImGui::TextUnformatted(info.author.c_str(), info.author.c_str() + info.author.size());
				if (info.version.value)
					ImGui::Text("%u.%u.%u.%u", info.version.number.major, info.version.number.minor, info.version.number.build, info.version.number.revision);
				if (!info.description.empty())
				{
					ImGui::PushTextWrapPos();
					ImGui::TextUnformatted(info.description.c_str(), info.description.c_str() + info.description.size());
					ImGui::PopTextWrapPos();
				}
				if (!info.website_url.empty())
					ImGui::TextLinkOpenURL(info.website_url.c_str());
				if (!info.issues_url.empty())
					ImGui::TextLinkOpenURL(info.issues_url.c_str());

				ImGui::EndGroup();

				if (info.settings_overlay_callback != nullptr)
				{
					ImGui::Spacing();
					ImGui::Separator();
					ImGui::Spacing();

					info.settings_overlay_callback(this);
				}
			}

			ImGui::EndChild();
		}
	}
	ImGui::EndChild();

	ImGui::Spacing();

	ImGui::SetCursorPosX((ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(_("Open developer documentation")).x) / 2);
	ImGui::TextLinkOpenURL(_("Open developer documentation"), "https://reshade.me/docs");
}
#endif

void reshade::runtime::draw_variable_editor()
{
	ImGui::BeginDisabled(_is_in_preset_transition);

	const ImVec2 popup_pos = ImGui::GetCursorScreenPos() + ImVec2(std::max(0.f, ImGui::GetContentRegionAvail().x * 0.5f - 200.0f), ImGui::GetFrameHeightWithSpacing());

	if (imgui::popup_button(_("Edit global preprocessor definitions"), ImGui::GetContentRegionAvail().x, ImGuiWindowFlags_NoMove))
	{
		ImGui::SetWindowPos(popup_pos);

		bool global_modified = false, preset_modified = false;
		float popup_height = (std::max(_global_preprocessor_definitions.size(), _preset_preprocessor_definitions[{}].size()) + 3) * ImGui::GetFrameHeightWithSpacing();
		popup_height = std::min(popup_height, ImGui::GetWindowViewport()->Size.y - popup_pos.y - 20.0f);
		popup_height = std::max(popup_height, 42.0f); // Ensure window always has a minimum height
		const float button_size = ImGui::GetFrameHeight();
		const float button_spacing = _imgui_context->Style.ItemInnerSpacing.x;

		ImGui::BeginChild("##definitions", ImVec2(30.0f * ImGui::GetFontSize(), popup_height));

		const float content_region_width = ImGui::GetContentRegionAvail().x;

		if (ImGui::BeginTabBar("##definition_types", ImGuiTabBarFlags_NoTooltip))
		{
			struct
			{
				std::string name;
				std::vector<std::pair<std::string, std::string>> &definitions;
				bool &modified;
			} const definition_types[] = {
				{ _("Global"), _global_preprocessor_definitions, global_modified },
				{ _("Current Preset"), _preset_preprocessor_definitions[{}], preset_modified },
			};

			for (const auto &type : definition_types)
			{
				if (ImGui::BeginTabItem(type.name.c_str()))
				{
					ImGui::Dummy(ImVec2());
					ImGui::SameLine(0, button_spacing);
					ImGui::TextUnformatted(_("Name"));
					ImGui::SameLine(content_region_width * 0.66666666f, button_spacing);
					ImGui::TextUnformatted(_("Value"));

					if (&type.modified == &preset_modified)
						ImGui::BeginDisabled(!_auto_save_preset);

					for (auto it = type.definitions.begin(); it != type.definitions.end();)
					{
						char name[128];
						name[it->first.copy(name, sizeof(name) - 1)] = '\0';
						char value[256];
						value[it->second.copy(value, sizeof(value) - 1)] = '\0';

						ImGui::PushID(static_cast<int>(std::distance(type.definitions.begin(), it)));

						ImGui::SetNextItemWidth(content_region_width * 0.66666666f - (button_spacing));
						type.modified |= ImGui::InputText("##name", name, sizeof(name), ImGuiInputTextFlags_CharsNoBlank | ImGuiInputTextFlags_CallbackCharFilter,
							[](ImGuiInputTextCallbackData *data) -> int { return data->EventChar == '=' || (data->EventChar != '_' && !isalnum(data->EventChar)); }); // Filter out invalid characters

						ImGui::SameLine(0, button_spacing);

						ImGui::SetNextItemWidth(content_region_width * 0.33333333f - (button_spacing + button_size));
						type.modified |= ImGui::InputText("##value", value, sizeof(value));

						ImGui::SameLine(0, button_spacing);

						if (imgui::confirm_button(ICON_FK_MINUS, button_size, _("Do you really want to remove the preprocessor definition '%s'?"), name))
						{
							type.modified = true;
							it = type.definitions.erase(it);
						}
						else
						{
							if (type.modified)
							{
								it->first = name;
								it->second = value;
							}

							++it;
						}

						ImGui::PopID();
					}

					ImGui::Dummy(ImVec2());
					ImGui::SameLine(0, content_region_width - button_size);
					if (ImGui::Button(ICON_FK_PLUS, ImVec2(button_size, 0)))
						type.definitions.emplace_back();

					if (&type.modified == &preset_modified)
						ImGui::EndDisabled();

					ImGui::EndTabItem();
				}
			}

			ImGui::EndTabBar();
		}

		ImGui::EndChild();

		const float apply_button_size = 8.0f * ImGui::GetFontSize();

		ImGui::Dummy(ImVec2());
		ImGui::SameLine(0, content_region_width - apply_button_size);
		if (ImGui::Button(ICON_FK_OK " " + _("Apply"), ImVec2(apply_button_size, 0)))
			ImGui::CloseCurrentPopup();

		if (global_modified)
			save_config();
		if (preset_modified)
			save_current_preset();
		if (global_modified || preset_modified)
			_was_preprocessor_popup_edited = true;

		ImGui::EndPopup();
	}
	else if (_was_preprocessor_popup_edited)
	{
		reload_effects();
		_was_preprocessor_popup_edited = false;
	}

	ImGui::BeginChild("##variables", ImVec2(0, 0), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollWithMouse);
	sherbet::smooth_scroll(); // SHERBET: 값 목록도 휠이 부드럽게 굴러간다
	if (_variable_editor_tabs)
		ImGui::BeginTabBar("##variables", ImGuiTabBarFlags_TabListPopupButton | ImGuiTabBarFlags_FittingPolicyScroll);

	for (size_t effect_index = 0, id = 0; effect_index < _effects.size(); ++effect_index)
	{
		reshade::effect &effect = _effects[effect_index];

		// Hide variables that are not currently used in any of the active effects
		// Also skip showing this effect in the variable list if it doesn't have any uniform variables to show
		if (!effect.rendering || (effect.uniforms.empty() && effect.definitions.empty()))
			continue;
		assert(effect.compiled);

		bool force_reload_effect = false;
		const bool is_focused = _focused_effect == effect_index;
		const std::string effect_name = effect.source_file.filename().u8string();

		// Create separate tab for every effect file
		if (_variable_editor_tabs)
		{
			ImGuiTabItemFlags flags = 0;
			if (is_focused)
				flags |= ImGuiTabItemFlags_SetSelected;

			if (!ImGui::BeginTabItem(effect_name.c_str(), nullptr, flags))
				continue;
			// Begin a new child here so scrolling through variables does not move the tab itself too
			ImGui::BeginChild("##tab");
		}
		else
		{
			if (is_focused || _effects_expanded_state & 1)
				ImGui::SetNextItemOpen(is_focused || (_effects_expanded_state >> 1) != 0);

			if (!ImGui::TreeNodeEx(effect_name.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
				continue; // Skip rendering invisible items
		}

		if (is_focused)
		{
			ImGui::SetScrollHereY(0.0f);
			_focused_effect = std::numeric_limits<size_t>::max();
		}

		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(_imgui_context->Style.FramePadding.x, 0));
		if (imgui::confirm_button(
				ICON_FK_UNDO " " + _("Reset all to default"),
				_variable_editor_tabs ? ImGui::GetContentRegionAvail().x : ImGui::CalcItemWidth(),
				_("Do you really want to reset all values in '%s' to their defaults?"), effect_name.c_str()))
		{
			// Reset all uniform variables
			for (uniform &variable_it : effect.uniforms)
				if (variable_it.special == special_uniform::none && !variable_it.annotation_as_uint("noreset"))
					reset_uniform_value(variable_it);

			// Reset all preprocessor definitions
			if (const auto preset_it = _preset_preprocessor_definitions.find({});
				preset_it != _preset_preprocessor_definitions.end() && !preset_it->second.empty())
			{
				for (const std::pair<std::string, std::string> &definition : effect.definitions)
				{
					if (const auto it = std::remove_if(preset_it->second.begin(), preset_it->second.end(),
							[&definition](const std::pair<std::string, std::string> &preset_definition) { return preset_definition.first == definition.first; });
						it != preset_it->second.end())
					{
						preset_it->second.erase(it, preset_it->second.end());
						force_reload_effect = true; // Need to reload after changing preprocessor defines so to get accurate defaults again
					}
				}
			}

			if (const auto preset_it = _preset_preprocessor_definitions.find(effect_name);
				preset_it != _preset_preprocessor_definitions.end() && !preset_it->second.empty())
			{
				_preset_preprocessor_definitions.erase(preset_it);
				force_reload_effect = true;
			}

			if (_auto_save_preset)
				save_current_preset();
			else
				_preset_is_modified = true;
		}
		ImGui::PopStyleVar();

		bool category_closed = false;
		bool category_visible = true;
		std::string current_category;

		size_t active_variable = 0;
		size_t active_variable_index = std::numeric_limits<size_t>::max();
		size_t hovered_variable = 0;
		size_t hovered_variable_index = std::numeric_limits<size_t>::max();

		for (size_t variable_index = 0; variable_index < effect.uniforms.size(); ++variable_index)
		{
			reshade::uniform &variable = effect.uniforms[variable_index];

			// Skip hidden and special variables
			if (variable.annotation_as_int("hidden") || variable.special != special_uniform::none)
			{
				if (variable.special == special_uniform::overlay_active)
					active_variable_index = variable_index;
				else if (variable.special == special_uniform::overlay_hovered)
					hovered_variable_index = variable_index;
				continue;
			}

			if (const std::string_view category = variable.annotation_as_string("ui_category");
				category != current_category)
			{
				current_category = category;

				if (!current_category.empty())
				{
					std::string category_label(get_localized_annotation(variable, "ui_category", _current_language));
					if (!_variable_editor_tabs)
					{
						size_t num_spaces = 0;
						for (float x = 0, space_x = ImGui::CalcTextSize(" ").x, width = (ImGui::CalcItemWidth() - ImGui::CalcTextSize(category_label.data()).x - 45) / 2; x < width; x += space_x)
							num_spaces++;
						category_label.insert(0, num_spaces, ' ');
						// Ensure widget ID does not change with varying width
						category_label += "###" + current_category;
						// Append a unique value so that the context menu does not contain duplicated widgets when a category is made current multiple times
						category_label += std::to_string(variable_index);
					}

					if (category_visible = true;
						variable.annotation_as_uint("ui_category_toggle") != 0)
						get_uniform_value(variable, &category_visible);

					if (category_visible)
					{
						ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_NoTreePushOnOpen;
						if (!variable.annotation_as_int("ui_category_closed"))
							flags |= ImGuiTreeNodeFlags_DefaultOpen;

						category_closed = !ImGui::TreeNodeEx(category_label.c_str(), flags);

						if (ImGui::BeginPopupContextItem(category_label.c_str()))
						{
							char label[64] = "";
							ImFormatString(label, IM_ARRAYSIZE(label), ICON_FK_UNDO " " + _("Reset all in '%s' to default"), current_category.c_str());

							if (imgui::confirm_button(
									label,
									ImGui::GetContentRegionAvail().x,
									_("Do you really want to reset all values in '%s' to their defaults?"), current_category.c_str()))
							{
								for (uniform &variable_it : effect.uniforms)
									if (variable_it.special == special_uniform::none && !variable_it.annotation_as_uint("noreset") &&
										variable_it.annotation_as_string("ui_category") == category)
										reset_uniform_value(variable_it);

								if (_auto_save_preset)
									save_current_preset();
								else
									_preset_is_modified = true;
							}

							ImGui::EndPopup();
						}
					}
					else
					{
						category_closed = false;
					}
				}
				else
				{
					category_closed = false;
					category_visible = true;
				}
			}

			// Skip rendering invisible items
			if (category_closed || (!category_visible && !variable.annotation_as_uint("ui_category_toggle")))
				continue;

			bool modified = false;
			bool is_default_value = true;

			ImGui::PushID(static_cast<int>(id++));

			reshadefx::constant value;
			switch (variable.type.base)
			{
			case reshadefx::type::t_bool:
				get_uniform_value(variable, value.as_uint, variable.type.components());
				for (size_t i = 0; is_default_value && i < variable.type.components(); i++)
					is_default_value = (value.as_uint[i] != 0) == (variable.initializer_value.as_uint[i] != 0);
				break;
			case reshadefx::type::t_int:
			case reshadefx::type::t_uint:
				get_uniform_value(variable, value.as_int, variable.type.components());
				is_default_value = std::memcmp(value.as_int, variable.initializer_value.as_int, variable.type.components() * sizeof(int)) == 0;
				break;
			case reshadefx::type::t_float:
				const float threshold = variable.annotation_as_float("ui_step", 0, 0.001f) * 0.75f + FLT_EPSILON;
				get_uniform_value(variable, value.as_float, variable.type.components());
				for (size_t i = 0; is_default_value && i < variable.type.components(); i++)
					is_default_value = std::abs(value.as_float[i] - variable.initializer_value.as_float[i]) < threshold;
				break;
			}

#if RESHADE_ADDON
			if (invoke_addon_event<addon_event::reshade_overlay_uniform_variable>(this, api::effect_uniform_variable{ reinterpret_cast<uintptr_t>(&variable) }))
			{
				reshadefx::constant new_value;
				switch (variable.type.base)
				{
				case reshadefx::type::t_bool:
					get_uniform_value(variable, new_value.as_uint, variable.type.components());
					for (size_t i = 0; !modified && i < variable.type.components(); i++)
						modified = (new_value.as_uint[i] != 0) != (value.as_uint[i] != 0);
					break;
				case reshadefx::type::t_int:
				case reshadefx::type::t_uint:
					get_uniform_value(variable, new_value.as_int, variable.type.components());
					modified = std::memcmp(new_value.as_int, value.as_int, variable.type.components() * sizeof(int)) != 0;
					break;
				case reshadefx::type::t_float:
					get_uniform_value(variable, new_value.as_float, variable.type.components());
					for (size_t i = 0; !modified && i < variable.type.components(); i++)
						modified = std::abs(new_value.as_float[i] - value.as_float[i]) > FLT_EPSILON;
					break;
				}
			}
			else
#endif
			{
				// Add spacing before variable widget
				for (int i = 0, spacing = variable.annotation_as_int("ui_spacing"); i < spacing; ++i)
					ImGui::Spacing();

				// Add user-configurable text before variable widget
				if (const std::string_view text = get_localized_annotation(variable, "ui_text", _current_language);
					!text.empty())
				{
					ImGui::PushTextWrapPos();
					ImGui::TextUnformatted(text.data(), text.data() + text.size());
					ImGui::PopTextWrapPos();
				}

				ImGui::BeginDisabled(variable.annotation_as_uint("noedit") != 0);

				std::string_view label = get_localized_annotation(variable, "ui_label", _current_language);
				if (label.empty())
					label = variable.name;
				const std::string_view ui_type = variable.annotation_as_string("ui_type");

				switch (variable.type.base)
				{
				case reshadefx::type::t_bool:
					{
						if (ui_type == "button")
						{
							if (ImGui::Button(label.data(), ImVec2(ImGui::CalcItemWidth(), 0)))
							{
								value.as_uint[0] = 1;
								modified = true;
							}
							else if (value.as_uint[0] != 0)
							{
								// Reset value again next frame after button was pressed
								value.as_uint[0] = 0;
								modified = true;
							}
						}
						else if (ui_type == "combo")
							modified = imgui::combo_with_buttons(label.data(), reinterpret_cast<bool *>(&value.as_uint[0]));
						else
							modified = imgui::checkbox_list(label.data(), get_localized_annotation(variable, "ui_items", _current_language), value.as_uint, variable.type.components());

						if (modified)
							set_uniform_value(variable, value.as_uint, variable.type.components());
					}
					break;
				case reshadefx::type::t_int:
				case reshadefx::type::t_uint:
					{
						const int ui_min_val = variable.annotation_as_int("ui_min", 0, ui_type == "slider" ? 0 : std::numeric_limits<int>::lowest());
						const int ui_max_val = variable.annotation_as_int("ui_max", 0, ui_type == "slider" ? 1 : std::numeric_limits<int>::max());
						const int ui_stp_val = variable.annotation_as_int("ui_step", 0, 1);

						// Append units
						std::string format = "%d";
						format += get_localized_annotation(variable, "ui_units", _current_language);

						if (ui_type == "slider")
							modified = imgui::slider_with_buttons(label.data(), variable.type.is_signed() ? ImGuiDataType_S32 : ImGuiDataType_U32, value.as_int, variable.type.rows, &ui_stp_val, &ui_min_val, &ui_max_val, format.c_str());
						else if (ui_type == "drag")
							modified = variable.annotation_as_int("ui_step") == 0 ?
								ImGui::DragScalarN(label.data(), variable.type.is_signed() ? ImGuiDataType_S32 : ImGuiDataType_U32, value.as_int, variable.type.rows, 1.0f, &ui_min_val, &ui_max_val, format.c_str()) :
								imgui::drag_with_buttons(label.data(), variable.type.is_signed() ? ImGuiDataType_S32 : ImGuiDataType_U32, value.as_int, variable.type.rows, &ui_stp_val, &ui_min_val, &ui_max_val, format.c_str());
						else if (ui_type == "list")
							modified = imgui::list_with_buttons(label.data(), get_localized_annotation(variable, "ui_items", _current_language), &value.as_int[0]);
						else if (ui_type == "combo")
							modified = imgui::combo_with_buttons(label.data(), get_localized_annotation(variable, "ui_items", _current_language), &value.as_int[0]);
						else if (ui_type == "radio")
							modified = imgui::radio_list(label.data(), get_localized_annotation(variable, "ui_items", _current_language), &value.as_int[0]);
						else if (variable.type.is_matrix())
							for (unsigned int row = 0; row < variable.type.rows; ++row)
								modified |= ImGui::InputScalarN((std::string(label) + " [row " + std::to_string(row) + ']').c_str(), variable.type.is_signed() ? ImGuiDataType_S32 : ImGuiDataType_U32, &value.as_int[variable.type.cols * row], variable.type.cols) || modified;
						else
							modified = ImGui::InputScalarN(label.data(), variable.type.is_signed() ? ImGuiDataType_S32 : ImGuiDataType_U32, value.as_int, variable.type.rows);

						if (modified)
							set_uniform_value(variable, value.as_int, variable.type.components());
					}
					break;
				case reshadefx::type::t_float:
					{
						const float ui_min_val = variable.annotation_as_float("ui_min", 0, ui_type == "slider" ? 0.0f : std::numeric_limits<float>::lowest());
						const float ui_max_val = variable.annotation_as_float("ui_max", 0, ui_type == "slider" ? 1.0f : std::numeric_limits<float>::max());
						const float ui_stp_val = variable.annotation_as_float("ui_step", 0, 0.001f);

						// Calculate display precision based on step value
						std::string precision_format = "%.0f";
						for (float x = 1.0f; x * ui_stp_val < 1.0f && precision_format[2] < '9'; x *= 10.0f)
							++precision_format[2]; // This changes the text to "%.1f", "%.2f", "%.3f", ...

						// Append units
						precision_format += get_localized_annotation(variable, "ui_units", _current_language);

						if (ui_type == "slider")
							modified = imgui::slider_with_buttons(label.data(), ImGuiDataType_Float, value.as_float, variable.type.rows, &ui_stp_val, &ui_min_val, &ui_max_val, precision_format.c_str());
						else if (ui_type == "drag")
							modified = variable.annotation_as_float("ui_step") == 0.0f ?
								ImGui::DragScalarN(label.data(), ImGuiDataType_Float, value.as_float, variable.type.rows, ui_stp_val, &ui_min_val, &ui_max_val, precision_format.c_str()) :
								imgui::drag_with_buttons(label.data(), ImGuiDataType_Float, value.as_float, variable.type.rows, &ui_stp_val, &ui_min_val, &ui_max_val, precision_format.c_str());
						else if (ui_type == "color" && variable.type.rows == 1)
							modified = imgui::slider_for_alpha_value(label.data(), value.as_float);
						else if (ui_type == "color" && variable.type.rows == 3)
							modified = ImGui::ColorEdit3(label.data(), value.as_float, ImGuiColorEditFlags_NoOptions);
						else if (ui_type == "color" && variable.type.rows == 4)
							modified = ImGui::ColorEdit4(label.data(), value.as_float, ImGuiColorEditFlags_NoOptions | ImGuiColorEditFlags_AlphaBar);
						else if (variable.type.is_matrix())
							for (unsigned int row = 0; row < variable.type.rows; ++row)
								modified |= ImGui::InputScalarN((std::string(label) + " [row " + std::to_string(row) + ']').c_str(), ImGuiDataType_Float, &value.as_float[variable.type.cols * row], variable.type.cols) || modified;
						else
							modified = ImGui::InputScalarN(label.data(), ImGuiDataType_Float, value.as_float, variable.type.rows);

						if (modified)
							set_uniform_value(variable, value.as_float, variable.type.components());
					}
					break;
				}

				ImGui::EndDisabled();

				// Display tooltip
				if (const std::string_view tooltip = get_localized_annotation(variable, "ui_tooltip", _current_language);
					!tooltip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
				{
					if (ImGui::BeginTooltip())
					{
						ImGui::TextUnformatted(tooltip.data(), tooltip.data() + tooltip.size());
						ImGui::EndTooltip();
					}
				}
			}

			if (ImGui::IsItemActive())
				active_variable = variable_index + 1;
			if (ImGui::IsItemHovered())
				hovered_variable = variable_index + 1;

			// Create context menu
			if (ImGui::BeginPopupContextItem("##context"))
			{
				ImGui::SetNextItemWidth(18.0f * ImGui::GetFontSize());
				if (variable.supports_toggle_key() &&
					_input != nullptr &&
					imgui::key_input_box("##toggle_key", variable.toggle_key_data, *_input))
					modified = true;

				if (ImGui::Button(ICON_FK_UNDO " " + _("Reset to default"), ImVec2(18.0f * ImGui::GetFontSize(), 0)))
				{
					modified = true;
					reset_uniform_value(variable);
					ImGui::CloseCurrentPopup();
				}

				ImGui::EndPopup();
			}

			if (!is_default_value && !variable.annotation_as_uint("noreset"))
			{
				ImGui::SameLine();
				if (ImGui::SmallButton(ICON_FK_UNDO))
				{
					modified = true;
					reset_uniform_value(variable);
				}
			}

			if (variable.toggle_key_data[0] != 0)
			{
				ImGui::SameLine(ImGui::GetContentRegionAvail().x - 120);
				ImGui::TextDisabled("%s", input::key_name(variable.toggle_key_data).c_str());
			}

			ImGui::PopID();

			// A value has changed, so save the current preset
			if (modified && !variable.annotation_as_uint("nosave"))
			{
				if (_auto_save_preset)
					save_current_preset();
				else
					_preset_is_modified = true;
			}
		}

		if (active_variable_index < effect.uniforms.size())
			set_uniform_value(effect.uniforms[active_variable_index], static_cast<uint32_t>(active_variable));
		if (hovered_variable_index < effect.uniforms.size())
			set_uniform_value(effect.uniforms[hovered_variable_index], static_cast<uint32_t>(hovered_variable));

		// Draw preprocessor definition list after all uniforms of an effect file
		std::vector<std::pair<std::string, std::string>> &effect_definitions = _preset_preprocessor_definitions[effect_name];
		std::vector<std::pair<std::string, std::string>>::iterator modified_definition;

		if (!effect.definitions.empty())
		{
			std::string category_label = _("Preprocessor definitions");
			if (!_variable_editor_tabs)
			{
				for (float x = 0, space_x = ImGui::CalcTextSize(" ").x, width = (ImGui::CalcItemWidth() - ImGui::CalcTextSize(category_label.c_str()).x - 45) / 2; x < width; x += space_x)
					category_label.insert(0, " ");
				category_label += "###ppdefinitions";
			}

			if (ImGui::TreeNodeEx(category_label.c_str(), ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_DefaultOpen))
			{
				for (const std::pair<std::string, std::string> &definition : effect.definitions)
				{
					std::vector<std::pair<std::string, std::string>> *definition_scope = nullptr;
					std::vector<std::pair<std::string, std::string>>::iterator definition_it;

					char value[256];
					if (get_preprocessor_definition(effect_name, definition.first, 0b111, definition_scope, definition_it))
						value[definition_it->second.copy(value, sizeof(value) - 1)] = '\0';
					else
						value[0] = '\0';

					if (ImGui::InputTextWithHint(definition.first.c_str(), definition.second.c_str(), value, sizeof(value), ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_EnterReturnsTrue))
					{
						if (value[0] == '\0') // An empty value removes the definition
						{
							if (definition_scope == &effect_definitions)
							{
								force_reload_effect = true;
								definition_scope->erase(definition_it);
							}
						}
						else
						{
							force_reload_effect = true;

							if (definition_scope == &effect_definitions)
							{
								definition_it->second = value;
								modified_definition = definition_it;
							}
							else
							{
								effect_definitions.emplace_back(definition.first, value);
								modified_definition = effect_definitions.end() - 1;
							}
						}
					}

					if (force_reload_effect) // Cannot compare iterators if definitions were just modified above
						continue;

					if (ImGui::BeginPopupContextItem())
					{
						if (ImGui::Button(ICON_FK_UNDO " " + _("Reset to default"), ImVec2(18.0f * ImGui::GetFontSize(), 0)))
						{
							if (definition_scope != nullptr)
							{
								force_reload_effect = true;
								definition_scope->erase(definition_it);
							}

							ImGui::CloseCurrentPopup();
						}

						ImGui::EndPopup();
					}

					if (definition_scope == &effect_definitions)
					{
						ImGui::PushID(definition_it->first.c_str());

						ImGui::SameLine();
						if (ImGui::SmallButton(ICON_FK_UNDO))
						{
							force_reload_effect = true;
							definition_scope->erase(definition_it);
						}

						ImGui::PopID();
					}
				}
			}
		}

		if (_variable_editor_tabs)
		{
			ImGui::EndChild();
			ImGui::EndTabItem();
		}
		else
		{
			ImGui::TreePop();
		}

		if (force_reload_effect)
		{
			save_current_preset();

			_preset_is_modified = false;

			const bool reload_successful_before = _last_reload_successful;

			// Reload current effect file
			if (!reload_effect(effect_index) && modified_definition != std::vector<std::pair<std::string, std::string>>::iterator())
			{
				// The preprocessor definition that was just modified caused the effect to not compile, so reset to default and try again
				effect_definitions.erase(modified_definition);

				if (reload_effect(effect_index))
				{
					_last_reload_successful = reload_successful_before;
					ImGui::OpenPopup("##pperror"); // Notify the user about this

					// Update preset again now, so that the removed preprocessor definition does not reappear on a reload
					// The preset is actually loaded again next frame to update the technique status (see 'update_effects'), so cannot use 'save_current_preset' here
					ini_file::load_cache(_current_preset_path).set(effect_name, "PreprocessorDefinitions", effect_definitions);
				}
			}

			// Reloading an effect file invalidates all textures, but the statistics window may already have drawn references to those, so need to reset it
			if (ImGuiWindow *const statistics_window = ImGui::FindWindowByName("###statistics"))
				statistics_window->DrawList->CmdBuffer.clear();
		}
	}

	if (ImGui::BeginPopup("##pperror"))
	{
		ImGui::TextColored(COLOR_RED, _("The effect failed to compile after this change, so reverted back to the default value."));
		ImGui::EndPopup();
	}

	if (_variable_editor_tabs)
		ImGui::EndTabBar();
	ImGui::EndChild();

	ImGui::EndDisabled();
}
// SHERBET: 효과 로드 실패를 빨간 오류로 띄울 만한가(티켓 A13). 판정은 sherbet_fxinfo.hpp.
//   - 텍스처 원본 실패가 있었다 → 효과별로 가를 수 없으니 예전처럼 true
//   - 실패한 효과가 하나도 안 보인다(원인을 모른다) → true
//   - 실패한 효과 가운데 지금 프리셋이 쓰는 것이 있다 → true
//   - 전부 프리셋이 안 쓰는 효과다 → false (목록에서 흐리게만 보여 준다)
// 프리셋 파일을 매 프레임 읽지 않도록 리로드 횟수·프리셋 경로·실패 수가 바뀔 때만 다시 계산한다.
bool reshade::runtime::sherbet_fx_errors_matter()
{
	if (_last_reload_successful)
		return false;
	if (_sherbet_tex_load_failed)
		return true;
	std::vector<std::string> failed;
	for (const effect &e : _effects)
		if (!e.compiled && !e.skipped)
			failed.push_back(e.source_file.filename().u8string());
	if (failed.empty())
		return true;
	if (_sherbet_fxerr_key_reload != _reload_count || _sherbet_fxerr_key_failed != failed.size() || _sherbet_fxerr_key_preset != _current_preset_path)
	{
		_sherbet_fxerr_key_reload = _reload_count;
		_sherbet_fxerr_key_failed = failed.size();
		_sherbet_fxerr_key_preset = _current_preset_path;
		_sherbet_fxerr_techniques.clear();
		ini_file::load_cache(_current_preset_path).get({}, "Techniques", _sherbet_fxerr_techniques);
		_sherbet_fxerr_matter = sherbet::fxinfo::any_failure_matters(_sherbet_fxerr_techniques, failed);
	}
	return _sherbet_fxerr_matter;
}

void reshade::runtime::draw_technique_editor()
{
	if (_reload_count != 0 && _effects.empty())
	{
		ImGui::PushStyleColor(ImGuiCol_Text, COLOR_YELLOW);
		ImGui::TextWrapped(_("No effect files (.fx) found in the configured effect search paths%c"), _effect_search_paths.empty() ? '.' : ':');
		for (const std::filesystem::path &search_path : _effect_search_paths)
			ImGui::Text("  %s", (g_reshade_base_path / search_path).lexically_normal().u8string().c_str());
		ImGui::Spacing();
		ImGui::TextWrapped(_("Go to the settings and configure the 'Effect search paths' option to point to the directory containing effect files, then hit 'Reload'!"));
		ImGui::PopStyleColor();
		return;
	}

	ImGui::BeginDisabled(_is_in_preset_transition);

	// SHERBET: 이펙트 필터 (전체 / 켜짐 / 즐겨찾기)
	{
		if (sherbet::pill_button("\xEC\xA0\x84\xEC\xB2\xB4", _sherbet_effect_filter == 0)) { _sherbet_effect_filter = 0; save_config(); } // "전체"
		ImGui::SameLine();
		if (sherbet::pill_button("\xEC\xBC\x9C\xEC\xA7\x90", _sherbet_effect_filter == 1)) { _sherbet_effect_filter = 1; save_config(); } // "켜짐"
		ImGui::SameLine();
		if (sherbet::pill_button(ICON_FK_STAR " \xEC\xA6\x90\xEA\xB2\xA8\xEC\xB0\xBE\xEA\xB8\xB0", _sherbet_effect_filter == 2)) { _sherbet_effect_filter = 2; save_config(); } // "즐겨찾기"
		ImGui::Spacing();
	}

	if (!_last_reload_successful)
	{
		sherbet_fx_errors_matter(); // SHERBET: 아래 흐림 판정이 쓸 프리셋 목록을 최신으로
		// Add fake items at the top for effects that failed to compile
		for (size_t effect_index = 0; effect_index < _effects.size(); ++effect_index)
		{
			const effect &effect = _effects[effect_index];

			if (effect.compiled || effect.skipped)
				continue;

			ImGui::PushID(static_cast<int>(_technique_sorting.size() + effect_index));

			// SHERBET: 지금 프리셋이 안 쓰는 효과의 실패는 흐리게 — 구매자가 다 고장 난 줄 알았다(티켓 A13, LONGEXPOSURE).
			// 판정 목록(_sherbet_fxerr_techniques)은 위 sherbet_fx_errors_matter() 가 이 프레임에 이미 채웠다.
			const bool fx_unused = !sherbet::fxinfo::preset_uses_effect(_sherbet_fxerr_techniques, effect.source_file.filename().u8string());
			ImGui::PushStyleColor(ImGuiCol_Text, fx_unused ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled) : COLOR_RED);
			ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);

			{
				char label[192] = "";
				ImFormatString(label, IM_ARRAYSIZE(label), _("[%s] failed to compile"), effect.source_file.filename().u8string().c_str());
				if (fx_unused)
					ImStrncpy(label + strlen(label), " \xC2\xB7 \xEC\xA7\x80\xEA\xB8\x88 \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEC\x9D\x80 \xEC\x95\x88 \xEC\x8D\xA8\xEC\x9A\x94", IM_ARRAYSIZE(label) - strlen(label)); // " · 지금 프리셋은 안 써요"

				bool value = false;
				ImGui::Checkbox(label, &value);
			}

			ImGui::PopItemFlag();

			// Display tooltip
			if ((fx_unused || !effect.errors.empty()) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_ForTooltip))
			{
				if (ImGui::BeginTooltip())
				{
					if (fx_unused)
					{
						ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(sherbet::active_theme().text)); // 위에서 흐린 색을 밀어 둔 상태라 본문색을 다시 준다
						ImGui::TextUnformatted("\xEC\xA7\x80\xEA\xB8\x88 \xED\x94\x84\xEB\xA6\xAC\xEC\x85\x8B\xEC\x9D\xB4 \xEC\x93\xB0\xEC\xA7\x80 \xEC\x95\x8A\xEB\x8A\x94 \xED\x9A\xA8\xEA\xB3\xBC\xEB\x9D\xBC \xEB\xAC\xB4\xEC\x8B\x9C\xED\x95\xB4\xEB\x8F\x84 \xEB\x8F\xBC\xEC\x9A\x94. \xED\x99\x94\xEB\xA9\xB4\xEC\x97\x90\xEB\x8A\x94 \xEC\x98\x81\xED\x96\xA5\xEC\x9D\xB4 \xEC\x97\x86\xEC\x96\xB4\xEC\x9A\x94."); // "지금 프리셋이 쓰지 않는 효과라 무시해도 돼요. 화면에는 영향이 없어요."
						ImGui::PopStyleColor();
						if (!effect.errors.empty())
							ImGui::Separator();
					}
					parse_errors(effect.errors,
						[](const std::string_view file, int line, const std::string_view message) {
							if (file.empty())
								ImGui::TextUnformatted(message.data(), message.data() + message.size());
							else
								ImGui::Text("%s(%d): %.*s", std::filesystem::path(file).filename().u8string().c_str(), line, message.size(), message.data());
						});
					ImGui::EndTooltip();
				}
			}

			ImGui::PopStyleColor();

			// Create context menu
			if (ImGui::IsMouseReleased(ImGuiMouseButton_Right) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup | ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::OpenPopup("##context", ImGuiPopupFlags_MouseButtonRight);

			if (ImGui::BeginPopup("##context"))
			{
				if (ImGui::Button(ICON_FK_FOLDER " " + _("Open folder in explorer"), ImVec2(18.0f * ImGui::GetFontSize(), 0)))
					utils::open_explorer(effect.source_file);

				ImGui::Separator();

				if (imgui::popup_button(ICON_FK_PENCIL " " + _("Edit source code"), 18.0f * ImGui::GetFontSize()))
				{
					std::unordered_map<std::string_view, std::string> file_errors_lookup;
					parse_errors(effect.errors,
						[&file_errors_lookup](const std::string_view file, int line, const std::string_view message) {
							if (file.empty())
								return;
							file_errors_lookup[file] += std::string(file) + '(' + std::to_string(line) + "): " + std::string(message) + '\n';
						});

					const auto source_file_errors_it = file_errors_lookup.find(effect.source_file.u8string());
					if (source_file_errors_it != file_errors_lookup.end())
						ImGui::PushStyleColor(ImGuiCol_Text, source_file_errors_it->second.find("error") != std::string::npos ? COLOR_RED : COLOR_YELLOW);

					std::filesystem::path source_file;
					if (ImGui::MenuItem(effect.source_file.filename().u8string().c_str()))
						source_file = effect.source_file;

					if (source_file_errors_it != file_errors_lookup.end())
					{
						if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
						{
							if (ImGui::BeginTooltip())
							{
								ImGui::TextUnformatted(source_file_errors_it->second.c_str(), source_file_errors_it->second.c_str() + source_file_errors_it->second.size());
								ImGui::EndTooltip();
							}
						}

						ImGui::PopStyleColor();
					}

					if (!effect.included_files.empty())
					{
						ImGui::Separator();

						for (const std::filesystem::path &included_file : effect.included_files)
						{
							// Color file entries that contain warnings or errors
							const auto included_file_errors_it = file_errors_lookup.find(included_file.u8string());
							if (included_file_errors_it != file_errors_lookup.end())
								ImGui::PushStyleColor(ImGuiCol_Text, included_file_errors_it->second.find("error") != std::string::npos ? COLOR_RED : COLOR_YELLOW);

							std::filesystem::path display_path = included_file.lexically_relative(effect.source_file.parent_path());
							if (display_path.empty())
								display_path = included_file.filename();
							if (ImGui::MenuItem(display_path.u8string().c_str()))
								source_file = included_file;

							if (included_file_errors_it != file_errors_lookup.end())
							{
								if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
								{
									if (ImGui::BeginTooltip())
									{
										ImGui::TextUnformatted(included_file_errors_it->second.c_str(), included_file_errors_it->second.c_str() + included_file_errors_it->second.size());
										ImGui::EndTooltip();
									}
								}

								ImGui::PopStyleColor();
							}
						}
					}

					ImGui::EndPopup();

					if (!source_file.empty())
					{
						open_code_editor(effect_index, source_file);
						ImGui::CloseCurrentPopup();
					}
				}

				for (size_t permutation_index = 0; permutation_index < effect.permutations.size(); ++permutation_index)
				{
					std::string label = _("Show compiled results");
					if (effect.permutations.size() > 1)
						label += " (" + std::to_string(permutation_index) + ")";

					if (!effect.permutations[permutation_index].generated_code.empty() &&
						imgui::popup_button(label.c_str(), 18.0f * ImGui::GetFontSize()))
					{
						const bool open_generated_code = ImGui::MenuItem(_("Generated code"));

						ImGui::EndPopup();

						if (open_generated_code)
						{
							open_code_editor(effect_index, permutation_index, std::string());
							ImGui::CloseCurrentPopup();
						}
					}
				}

				ImGui::EndPopup();
			}

			ImGui::PopID();
		}
	}

	size_t hovered_technique_index = std::numeric_limits<size_t>::max();

	for (size_t index = 0; index < _technique_sorting.size(); ++index)
	{
		const size_t technique_index = _technique_sorting[index];
		{
			technique &tech = _techniques[technique_index];
			const effect &effect = _effects[tech.effect_index];

			// Skip hidden techniques
			if (tech.hidden || !effect.compiled)
				continue;

			// SHERBET: 필터 적용 (PushID 이전이라 ID 스택 안전)
			if (_sherbet_effect_filter == 1 && !tech.enabled)
				continue;
			if (_sherbet_effect_filter == 2 && _sherbet_fav.count(tech.name) == 0)
				continue;

			bool modified = false;

			ImGui::PushID(static_cast<int>(index));

			// Draw border around the item if it is selected
			const bool draw_border = _selected_technique == index;
			if (draw_border)
				ImGui::Separator();

			// Prevent user from disabling the technique when it is set to always be enabled via annotation
			const bool force_enabled = tech.annotation_as_int("enabled");

#if RESHADE_ADDON
			if (bool was_enabled = tech.enabled;
				invoke_addon_event<addon_event::reshade_overlay_technique>(this, api::effect_technique { reinterpret_cast<uintptr_t>(&tech) }))
			{
				modified = tech.enabled != was_enabled;
			}
			else
#endif
			{
				ImGui::BeginDisabled(tech.annotation_as_uint("noedit") != 0);

				// Gray out disabled techniques
				ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(tech.enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled));

				std::string label(get_localized_annotation(tech, "ui_label", _current_language));
				if (label.empty())
					label = tech.name;
				label += " [" + effect.source_file.filename().u8string() + ']';

				if (bool status = tech.enabled;
					sherbet::toggle(label.c_str(), &status) && !force_enabled)
				{
					modified = true;

					if (status)
						enable_technique(tech);
					else
						disable_technique(tech);
				}

				ImGui::PopStyleColor();

				ImGui::EndDisabled();

				// Display tooltip
				if (const std::string_view tooltip = get_localized_annotation(tech, "ui_tooltip", _current_language);
					!tooltip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
				{
					if (ImGui::BeginTooltip())
					{
						ImGui::TextUnformatted(tooltip.data(), tooltip.data() + tooltip.size());
						ImGui::EndTooltip();
					}
				}
			}

			if (ImGui::IsItemActive())
				_selected_technique = index;
			if (ImGui::IsItemClicked())
				_focused_effect = tech.effect_index;
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_RectOnly | ImGuiHoveredFlags_AllowWhenDisabled))
				hovered_technique_index = index;

			// Create context menu
			if (ImGui::BeginPopupContextItem("##context"))
			{
				ImGui::TextUnformatted(tech.name.c_str(), tech.name.c_str() + tech.name.size());
				ImGui::Separator();

				ImGui::SetNextItemWidth(18.0f * ImGui::GetFontSize());
				if (_input != nullptr && !force_enabled &&
					imgui::key_input_box("##toggle_key", tech.toggle_key_data, *_input))
				{
					if (_auto_save_preset)
						save_current_preset();
					else
						_preset_is_modified = true;
				}

				const bool is_not_top = index > 0;
				const bool is_not_bottom = index < _technique_sorting.size() - 1;

				if (is_not_top && ImGui::Button(_("Move to top"), ImVec2(18.0f * ImGui::GetFontSize(), 0)))
				{
					std::vector<size_t> technique_indices = _technique_sorting;
					technique_indices.insert(technique_indices.begin(), technique_indices[index]);
					technique_indices.erase(technique_indices.begin() + 1 + index);
					reorder_techniques(std::move(technique_indices));

					if (_auto_save_preset)
						save_current_preset();
					else
						_preset_is_modified = true;

					ImGui::CloseCurrentPopup();
				}
				if (is_not_bottom && ImGui::Button(_("Move to bottom"), ImVec2(18.0f * ImGui::GetFontSize(), 0)))
				{
					std::vector<size_t> technique_indices = _technique_sorting;
					technique_indices.push_back(technique_indices[index]);
					technique_indices.erase(technique_indices.begin() + index);
					reorder_techniques(std::move(technique_indices));

					if (_auto_save_preset)
						save_current_preset();
					else
						_preset_is_modified = true;

					ImGui::CloseCurrentPopup();
				}

				if (is_not_top || is_not_bottom || (_input != nullptr && !force_enabled))
					ImGui::Separator();

				// SHERBET: 즐겨찾기 토글
				{
					const bool is_fav = _sherbet_fav.count(tech.name) != 0;
					const char *fav_label = is_fav
						? ICON_FK_STAR "  \xEC\xA6\x90\xEA\xB2\xA8\xEC\xB0\xBE\xEA\xB8\xB0 \xED\x95\xB4\xEC\xA0\x9C" // "즐겨찾기 해제"
						: ICON_FK_STAR "  \xEC\xA6\x90\xEA\xB2\xA8\xEC\xB0\xBE\xEA\xB8\xB0 \xEC\xB6\x94\xEA\xB0\x80"; // "즐겨찾기 추가"
					if (ImGui::Button(fav_label, ImVec2(18.0f * ImGui::GetFontSize(), 0)))
					{
						if (is_fav) _sherbet_fav.erase(tech.name); else _sherbet_fav.insert(tech.name);
						save_config();
						ImGui::CloseCurrentPopup();
					}
					ImGui::Separator();
				}

				if (ImGui::Button(ICON_FK_FOLDER " " + _("Open folder in explorer"), ImVec2(18.0f * ImGui::GetFontSize(), 0)))
					utils::open_explorer(effect.source_file);

				ImGui::Separator();

				if (imgui::popup_button(ICON_FK_PENCIL " " + _("Edit source code"), 18.0f * ImGui::GetFontSize()))
				{
					std::filesystem::path source_file;
					if (ImGui::MenuItem(effect.source_file.filename().u8string().c_str()))
						source_file = effect.source_file;

					if (!effect.preprocessed)
					{
						// Force preprocessor to run to update included files
						load_effect(effect.source_file, ini_file::load_cache(_current_preset_path), tech.effect_index, 0, true, true);
					}

					if (!effect.included_files.empty())
					{
						ImGui::Separator();

						for (const std::filesystem::path &included_file : effect.included_files)
						{
							std::filesystem::path display_path = included_file.lexically_relative(effect.source_file.parent_path());
							if (display_path.empty())
								display_path = included_file.filename();
							if (ImGui::MenuItem(display_path.u8string().c_str()))
								source_file = included_file;
						}
					}

					ImGui::EndPopup();

					if (!source_file.empty())
					{
						open_code_editor(tech.effect_index, source_file);
						ImGui::CloseCurrentPopup();
					}
				}

				for (size_t permutation_index = 0; permutation_index < effect.permutations.size(); ++permutation_index)
				{
					std::string label = _("Show compiled results");
					if (effect.permutations.size() > 1)
						label += " (" + std::to_string(permutation_index) + ")";

					if (!effect.permutations[permutation_index].generated_code.empty() &&
						imgui::popup_button(label.c_str(), 18.0f * ImGui::GetFontSize()))
					{
						const bool open_generated_code = ImGui::MenuItem(_("Generated code"));

						ImGui::Separator();

						std::string entry_point_name;
						for (const std::pair<std::string, reshadefx::shader_type> &entry_point : effect.permutations[permutation_index].module.entry_points)
							if (const auto assembly_it = effect.permutations[permutation_index].assembly.find(entry_point.first);
								assembly_it != effect.permutations[permutation_index].assembly.end() && ImGui::MenuItem(entry_point.first.c_str()))
								entry_point_name = entry_point.first;

						ImGui::EndPopup();

						if (open_generated_code || !entry_point_name.empty())
						{
							open_code_editor(tech.effect_index, permutation_index, entry_point_name);
							ImGui::CloseCurrentPopup();
						}
					}
				}

				ImGui::EndPopup();
			}

			// SHERBET: 효과 한 줄 설명(sherbet_fxinfo.hpp) — "DPX 가 뭐예요" 문의가 반복됐다. 이름 옆에 흐리게,
			// 자리가 모자라면 이름 아래 줄에. 모르는 파일은 아무것도 안 붙인다.
			if (const char *const fx_desc = sherbet::fxinfo::describe(effect.source_file.filename().u8string()))
			{
				const float key_room = tech.toggle_key_data[0] != 0 ? 10.0f * ImGui::GetFontSize() : 0.0f;
				const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - key_room; // 커서는 토글 다음 줄 맨 앞
				const float spacing = _imgui_context->Style.ItemSpacing.x;
				if (ImGui::GetItemRectMax().x + spacing + ImGui::CalcTextSize(fx_desc).x <= right)
				{
					ImGui::SameLine();
					ImGui::TextDisabled("%s", fx_desc);
				}
				else
				{
					ImGui::Indent(ImGui::GetFrameHeight() * 2.0f);
					ImGui::TextDisabled("%s", fx_desc);
					ImGui::Unindent(ImGui::GetFrameHeight() * 2.0f);
				}
			}

			if (tech.toggle_key_data[0] != 0)
			{
				ImGui::SameLine(ImGui::GetContentRegionAvail().x - 10.0f * ImGui::GetFontSize());
				ImGui::TextDisabled("%s", input::key_name(tech.toggle_key_data).c_str());
			}

			if (draw_border)
				ImGui::Separator();

			ImGui::PopID();

			if (modified)
			{
				if (_auto_save_preset)
					save_current_preset();
				else
					_preset_is_modified = true;
			}
		}
	}

	ImGui::EndDisabled();

	// Move the selected technique to the position of the mouse in the list
	if (_selected_technique < _technique_sorting.size() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
	{
		if (hovered_technique_index < _technique_sorting.size() && hovered_technique_index != _selected_technique)
		{
			std::vector<size_t> technique_indices = _technique_sorting;

			const auto move_technique = [this, &technique_indices](size_t from_index, size_t to_index) {
				if (to_index < from_index) // Up
					for (size_t i = from_index; to_index < i; --i)
						std::swap(technique_indices[i - 1], technique_indices[i]);
				else // Down
					for (size_t i = from_index; i < to_index; ++i)
						std::swap(technique_indices[i], technique_indices[i + 1]);
			};

			move_technique(_selected_technique, hovered_technique_index);

			// Pressing shift moves all techniques from the same effect file to the new location as well
			if (_imgui_context->IO.KeyShift)
			{
				for (size_t i = hovered_technique_index + 1, offset = 1; i < technique_indices.size(); ++i)
				{
					if (_techniques[technique_indices[i]].effect_index == _focused_effect)
					{
						if ((i - hovered_technique_index) > offset)
							move_technique(i, hovered_technique_index + offset);
						offset++;
					}
				}
				for (size_t i = hovered_technique_index - 1, offset = 0; i >= 0 && i != std::numeric_limits<size_t>::max(); --i)
				{
					if (_techniques[technique_indices[i]].effect_index == _focused_effect)
					{
						offset++;
						if ((hovered_technique_index - i) > offset)
							move_technique(i, hovered_technique_index - offset);
					}
				}
			}

			reorder_techniques(std::move(technique_indices));
			_selected_technique = hovered_technique_index;

			if (_auto_save_preset)
				save_current_preset();
			else
				_preset_is_modified = true;
		}
	}
	else
	{
		_selected_technique = std::numeric_limits<size_t>::max();
	}
}

void reshade::runtime::open_code_editor(size_t effect_index, size_t permutation_index, const std::string &entry_point)
{
	assert(effect_index < _effects.size());

	const std::filesystem::path &path = _effects[effect_index].source_file;

	if (const auto it = std::find_if(_editors.begin(), _editors.end(),
			[effect_index, permutation_index, &path, &entry_point](const editor_instance &instance) {
				return instance.effect_index == effect_index && instance.permutation_index == permutation_index && instance.file_path == path && instance.generated && instance.entry_point_name == entry_point;
			});
		it != _editors.end())
	{
		it->selected = true;
		open_code_editor(*it);
	}
	else
	{
		editor_instance instance { effect_index, permutation_index, path, entry_point, true, true };
		open_code_editor(instance);
		_editors.push_back(std::move(instance));
	}
}
void reshade::runtime::open_code_editor(size_t effect_index, const std::filesystem::path &path)
{
	assert(effect_index < _effects.size());

	if (const auto it = std::find_if(_editors.begin(), _editors.end(),
			[effect_index, &path](const editor_instance &instance) {
				return instance.effect_index == effect_index && instance.file_path == path && !instance.generated;
			});
		it != _editors.end())
	{
		it->selected = true;
		open_code_editor(*it);
	}
	else
	{
		editor_instance instance { effect_index, std::numeric_limits<size_t>::max(), path, std::string(), true, false };
		open_code_editor(instance);
		_editors.push_back(std::move(instance));
	}
}
void reshade::runtime::open_code_editor(editor_instance &instance) const
{
	const effect &effect = _effects[instance.effect_index];

	if (instance.generated)
	{
		const effect::permutation &permutation = effect.permutations[instance.permutation_index];

		if (instance.entry_point_name.empty())
			instance.editor.set_text(permutation.generated_code);
		else
			instance.editor.set_text(permutation.assembly.at(instance.entry_point_name));
		instance.editor.set_readonly(true);
		return; // Errors only apply to the effect source, not generated code
	}

	// Only update text if there is no undo history (in which case it can be assumed that the text is already up-to-date)
	if (!instance.editor.is_modified() && !instance.editor.can_undo())
	{
		if (FILE *const file = _wfsopen(instance.file_path.c_str(), L"rb", SH_DENYWR))
		{
			fseek(file, 0, SEEK_END);
			const size_t file_size = ftell(file);
			fseek(file, 0, SEEK_SET);

			std::string text(file_size, '\0');
			fread(text.data(), 1, file_size, file);

			fclose(file);

			instance.editor.set_text(text);
			instance.editor.set_readonly(false);
		}
	}

	instance.editor.clear_errors();

	parse_errors(effect.errors,
		[&instance](const std::string_view file, int line, const std::string_view message) {
			// Ignore errors that aren't in the current source file
			if (file.empty() || file != instance.file_path.u8string())
				return;

			instance.editor.add_error(line, message, message.find("error") == std::string::npos);
		});
}
void reshade::runtime::draw_code_editor(editor_instance &instance)
{
	if (!instance.generated &&
		(ImGui::Button(ICON_FK_FLOPPY " " + _("Save"), ImVec2(ImGui::GetContentRegionAvail().x, 0)) ||
			(_input != nullptr && _input->is_key_pressed('S', true, false, false))))
	{
		// Write current editor text to file
		if (FILE *const file = _wfsopen(instance.file_path.c_str(), L"wb", SH_DENYWR))
		{
			const std::string text = instance.editor.get_text();
			fwrite(text.data(), 1, text.size(), file);
			fclose(file);
		}

		if (!is_loading() && instance.effect_index < _effects.size())
		{
			// Clear modified flag, so that errors are updated next frame (see 'update_effects')
			instance.editor.clear_modified();

			reload_effect(instance.effect_index);

			// Reloading an effect file invalidates all textures, but the statistics window may already have drawn references to those, so need to reset it
			if (ImGuiWindow *const statistics_window = ImGui::FindWindowByName("###statistics"))
				statistics_window->DrawList->CmdBuffer.clear();
		}
	}

	instance.editor.render("##editor", _editor_palette, false, _imgui_context->IO.Fonts->Fonts[_imgui_context->IO.Fonts->Fonts.Size - 1], _editor_font_size);

	// Disable keyboard shortcuts when the window is focused so they don't get triggered while editing text
	const bool is_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
	_ignore_shortcuts |= is_focused;

	// Disable keyboard navigation starting with next frame when editor is focused so that the Alt key can be used without it switching focus to the menu bar
	if (is_focused)
		_imgui_context->IO.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
	else // Enable navigation again if focus is lost
		_imgui_context->IO.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
}

bool reshade::runtime::init_imgui_resources()
{
	// Adjust default font size based on the vertical resolution
	if (_font_size == 13.0f)
		_imgui_context->Style.FontScaleMain = _height >= 2160 ? 2.0f : _height >= 1440 ? 1.5f : 1.0f;

	const bool has_combined_sampler_and_view = _device->check_capability(api::device_caps::sampler_with_resource_view);

	if (_imgui_sampler_state == 0)
	{
		api::sampler_desc sampler_desc = {};
		sampler_desc.filter = api::filter_mode::min_mag_mip_linear;
		sampler_desc.address_u = api::texture_address_mode::clamp;
		sampler_desc.address_v = api::texture_address_mode::clamp;
		sampler_desc.address_w = api::texture_address_mode::clamp;

		if (!_device->create_sampler(sampler_desc, &_imgui_sampler_state))
		{
			log::message(log::level::error, "Failed to create ImGui sampler object!");
			return false;
		}
	}

	if (_imgui_pipeline_layout == 0)
	{
		uint32_t num_layout_params = 0;
		api::pipeline_layout_param layout_params[3];

		if (has_combined_sampler_and_view)
		{
			layout_params[num_layout_params++] = api::descriptor_range { 0, 0, 0, 1, api::shader_stage::pixel, 1, api::descriptor_type::sampler_with_resource_view }; // s0
		}
		else
		{
			layout_params[num_layout_params++] = api::descriptor_range { 0, 0, 0, 1, api::shader_stage::pixel, 1, api::descriptor_type::sampler }; // s0
			layout_params[num_layout_params++] = api::descriptor_range { 0, 0, 0, 1, api::shader_stage::pixel, 1, api::descriptor_type::shader_resource_view }; // t0
		}

		layout_params[num_layout_params++] = api::constant_range { 0, 0, 0, 18, api::shader_stage::vertex | api::shader_stage::pixel }; // b0

		if (!_device->create_pipeline_layout(num_layout_params, layout_params, &_imgui_pipeline_layout))
		{
			log::message(log::level::error, "Failed to create ImGui pipeline layout!");
			return false;
		}
	}

	if (_imgui_pipeline != 0)
		return true;

	const resources::data_resource vs_res = resources::load_data_resource(
		_renderer_id >= 0x20000 ? IDR_IMGUI_VS_SPIRV :
		_renderer_id >= 0x10000 ? IDR_IMGUI_VS_GLSL :
		_renderer_id >= 0x0a000 ? IDR_IMGUI_VS_4_0 : IDR_IMGUI_VS_3_0);
	api::shader_desc vs_desc;
	vs_desc.code = vs_res.data;
	vs_desc.code_size = vs_res.data_size;

	const resources::data_resource ps_res = resources::load_data_resource(
		_renderer_id >= 0x20000 ? IDR_IMGUI_PS_SPIRV :
		_renderer_id >= 0x10000 ? IDR_IMGUI_PS_GLSL :
		_renderer_id >= 0x0a000 ? IDR_IMGUI_PS_4_0 : IDR_IMGUI_PS_3_0);
	api::shader_desc ps_desc;
	ps_desc.code = ps_res.data;
	ps_desc.code_size = ps_res.data_size;

	std::vector<api::pipeline_subobject> subobjects;
	subobjects.push_back({ api::pipeline_subobject_type::vertex_shader, 1, &vs_desc });
	subobjects.push_back({ api::pipeline_subobject_type::pixel_shader, 1, &ps_desc });

	const api::input_element input_layout[3] = {
		{ 0, "POSITION", 0, api::format::r32g32_float,   0, offsetof(ImDrawVert, pos), sizeof(ImDrawVert), 0 },
		{ 1, "TEXCOORD", 0, api::format::r32g32_float,   0, offsetof(ImDrawVert, uv ), sizeof(ImDrawVert), 0 },
		{ 2, "COLOR",    0, api::format::r8g8b8a8_unorm, 0, offsetof(ImDrawVert, col), sizeof(ImDrawVert), 0 }
	};
	subobjects.push_back({ api::pipeline_subobject_type::input_layout, 3, (void *)input_layout });

	api::primitive_topology topology = api::primitive_topology::triangle_list;
	subobjects.push_back({ api::pipeline_subobject_type::primitive_topology, 1, &topology });

	api::blend_desc blend_state;
	blend_state.blend_enable[0] = true;
	blend_state.source_color_blend_factor[0] = api::blend_factor::source_alpha;
	blend_state.dest_color_blend_factor[0] = api::blend_factor::one_minus_source_alpha;
	blend_state.color_blend_op[0] = api::blend_op::add;
	blend_state.source_alpha_blend_factor[0] = api::blend_factor::one;
	blend_state.dest_alpha_blend_factor[0] = api::blend_factor::one_minus_source_alpha;
	blend_state.alpha_blend_op[0] = api::blend_op::add;
	blend_state.render_target_write_mask[0] = 0xF;
	subobjects.push_back({ api::pipeline_subobject_type::blend_state, 1, &blend_state });

	api::rasterizer_desc rasterizer_state;
	rasterizer_state.cull_mode = api::cull_mode::none;
	rasterizer_state.scissor_enable = true;
	subobjects.push_back({ api::pipeline_subobject_type::rasterizer_state, 1, &rasterizer_state });

	api::depth_stencil_desc depth_stencil_state;
	depth_stencil_state.depth_enable = false;
	depth_stencil_state.stencil_enable = false;
	subobjects.push_back({ api::pipeline_subobject_type::depth_stencil_state, 1, &depth_stencil_state });

	// Always choose non-sRGB format variant, since 'render_imgui_draw_data' is called with the non-sRGB render target (see 'draw_gui')
	api::format render_target_format = api::format_to_default_typed(_back_buffer_format, 0);
	subobjects.push_back({ api::pipeline_subobject_type::render_target_formats, 1, &render_target_format });

	if (!_device->create_pipeline(_imgui_pipeline_layout, static_cast<uint32_t>(subobjects.size()), subobjects.data(), &_imgui_pipeline))
	{
		log::message(log::level::error, "Failed to create ImGui pipeline!");
		return false;
	}

	return true;
}
void reshade::runtime::render_imgui_draw_data(api::command_list *cmd_list, ImDrawData *draw_data, api::resource_view rtv)
{
	assert(draw_data->Textures != nullptr);
	for (ImTextureData *const texture_data : *draw_data->Textures)
	{
		if (texture_data->Status == ImTextureStatus_OK)
			continue;

		if (texture_data->Status == ImTextureStatus_WantCreate)
		{
			assert(texture_data->GetTexID() == ImTextureID_Invalid);

			api::format format = api::format::unknown;
			switch (texture_data->Format)
			{
			case ImTextureFormat_RGBA32:
				format = api::format::r8g8b8a8_unorm;
				break;
			case ImTextureFormat_Alpha8:
				format = api::format::r8_unorm;
				break;
			}

			const api::subresource_data initial_data = { texture_data->GetPixels(), static_cast<uint32_t>(texture_data->GetPitch()), static_cast<uint32_t>(texture_data->GetSizeInBytes()) };

			api::resource imgui_tex;
			if (!_device->create_resource(
					api::resource_desc(texture_data->Width, texture_data->Height, 1, 1, format, 1, api::memory_heap::default_, api::resource_usage::shader_resource | api::resource_usage::copy_dest),
					&initial_data, api::resource_usage::shader_resource, &imgui_tex))
			{
				log::message(log::level::error, "Failed to create imgui texture resource!");

				texture_data->SetStatus(ImTextureStatus_Destroyed);
				continue;
			}

			api::resource_view imgui_srv;
			if (!_device->create_resource_view(imgui_tex, api::resource_usage::shader_resource, api::resource_view_desc(format), &imgui_srv))
			{
				log::message(log::level::error, "Failed to create imgui texture resource view!");

				_device->destroy_resource(imgui_tex);

				texture_data->SetStatus(ImTextureStatus_Destroyed);
				continue;
			}

			texture_data->SetTexID(imgui_srv.handle);
			texture_data->SetStatus(ImTextureStatus_OK);
			continue;
		}

		if (texture_data->Status == ImTextureStatus_WantUpdates)
		{
			const auto imgui_srv = api::resource_view { texture_data->GetTexID() };
			const auto imgui_tex = _device->get_resource_from_view(imgui_srv);

			cmd_list->barrier(imgui_tex, api::resource_usage::shader_resource, api::resource_usage::copy_dest);
			for (const ImTextureRect &update_rect : texture_data->Updates)
			{
				api::subresource_box box;
				box.left = update_rect.x;
				box.top = update_rect.y;
				box.front = 0;
				box.right = update_rect.x + update_rect.w;
				box.bottom = update_rect.y + update_rect.h;
				box.back = 1;

				cmd_list->update_texture_region(
					api::subresource_data { texture_data->GetPixelsAt(update_rect.x, update_rect.y), static_cast<uint32_t>(texture_data->GetPitch()), static_cast<uint32_t>(texture_data->GetSizeInBytes()) },
					imgui_tex,
					0,
					&box);
			}
			cmd_list->barrier(imgui_tex, api::resource_usage::copy_dest, api::resource_usage::shader_resource);

			texture_data->SetStatus(ImTextureStatus_OK);
			continue;
		}

		if (texture_data->Status == ImTextureStatus_WantDestroy && texture_data->UnusedFrames > 8)
		{
			const auto imgui_srv = api::resource_view { texture_data->GetTexID() };
			const auto imgui_tex = _device->get_resource_from_view(imgui_srv);

			_device->destroy_resource_view(imgui_srv);
			_device->destroy_resource(imgui_tex);

			texture_data->SetTexID(ImTextureID_Invalid);
			texture_data->SetStatus(ImTextureStatus_Destroyed);
			continue;
		}
	}

	// Need to multi-buffer vertex data so not to modify data below when the previous frame is still in flight
	const size_t buffer_index = _frame_count % (_renderer_id & 0x20000 ? 8 : 4);
	assert(buffer_index < std::size(_imgui_vertices));

	// Create and grow vertex/index buffers if needed
	if (_imgui_num_indices[buffer_index] < draw_data->TotalIdxCount)
	{
		if (_imgui_indices[buffer_index] != 0)
		{
			_graphics_queue->wait_idle(); // Be safe and ensure nothing still uses this buffer

			_device->destroy_resource(_imgui_indices[buffer_index]);
		}

		const int new_size = draw_data->TotalIdxCount + 10000;
		if (!_device->create_resource(api::resource_desc(new_size * sizeof(ImDrawIdx), api::memory_heap::upload, api::resource_usage::index_buffer), nullptr, api::resource_usage::cpu_access, &_imgui_indices[buffer_index]))
		{
			log::message(log::level::error, "Failed to create ImGui index buffer!");
			return;
		}

		_device->set_resource_name(_imgui_indices[buffer_index], "ImGui index buffer");

		_imgui_num_indices[buffer_index] = new_size;
	}
	if (_imgui_num_vertices[buffer_index] < draw_data->TotalVtxCount)
	{
		if (_imgui_vertices[buffer_index] != 0)
		{
			_graphics_queue->wait_idle();

			_device->destroy_resource(_imgui_vertices[buffer_index]);
		}

		const int new_size = draw_data->TotalVtxCount + 5000;
		if (!_device->create_resource(api::resource_desc(new_size * sizeof(ImDrawVert), api::memory_heap::upload, api::resource_usage::vertex_buffer), nullptr, api::resource_usage::cpu_access, &_imgui_vertices[buffer_index]))
		{
			log::message(log::level::error, "Failed to create ImGui vertex buffer!");
			return;
		}

		_device->set_resource_name(_imgui_vertices[buffer_index], "ImGui vertex buffer");

		_imgui_num_vertices[buffer_index] = new_size;
	}

#ifndef NDEBUG
	cmd_list->begin_debug_event("ReShade overlay");
#endif

	if (ImDrawIdx *idx_dst;
		_device->map_buffer_region(_imgui_indices[buffer_index], 0, UINT64_MAX, api::map_access::write_only, reinterpret_cast<void **>(&idx_dst)))
	{
		for (int n = 0; n < draw_data->CmdListsCount; ++n)
		{
			const ImDrawList *const draw_list = draw_data->CmdLists[n];
			std::memcpy(idx_dst, draw_list->IdxBuffer.Data, draw_list->IdxBuffer.Size * sizeof(ImDrawIdx));
			idx_dst += draw_list->IdxBuffer.Size;
		}

		_device->unmap_buffer_region(_imgui_indices[buffer_index]);
	}
	if (ImDrawVert *vtx_dst;
		_device->map_buffer_region(_imgui_vertices[buffer_index], 0, UINT64_MAX, api::map_access::write_only, reinterpret_cast<void **>(&vtx_dst)))
	{
		for (int n = 0; n < draw_data->CmdListsCount; ++n)
		{
			const ImDrawList *const draw_list = draw_data->CmdLists[n];
			std::memcpy(vtx_dst, draw_list->VtxBuffer.Data, draw_list->VtxBuffer.Size * sizeof(ImDrawVert));
			vtx_dst += draw_list->VtxBuffer.Size;
		}

		_device->unmap_buffer_region(_imgui_vertices[buffer_index]);
	}

	api::render_pass_render_target_desc render_target = {};
	render_target.view = rtv;

	cmd_list->begin_render_pass(1, &render_target, nullptr);

	// Setup render state
	cmd_list->bind_pipeline(api::pipeline_stage::all_graphics, _imgui_pipeline);

	cmd_list->bind_index_buffer(_imgui_indices[buffer_index], 0, sizeof(ImDrawIdx));
	cmd_list->bind_vertex_buffer(0, _imgui_vertices[buffer_index], 0, sizeof(ImDrawVert));

	const api::viewport viewport = { 0, 0, draw_data->DisplaySize.x, draw_data->DisplaySize.y, 0.0f, 1.0f };
	cmd_list->bind_viewports(0, 1, &viewport);

	// Setup orthographic projection matrix
	const bool flip_y = (_renderer_id & 0x10000) != 0 && !_is_vr;
	const bool adjust_half_pixel = _renderer_id < 0xa000; // Bake half-pixel offset into matrix in D3D9
	const bool depth_clip_zero_to_one = (_renderer_id & 0x10000) == 0;

	const struct {
		float ortho_projection[16];
		api::color_space color_space;
		float hdr_overlay_brightness;
	} push_constants = {
		{
			2.0f / draw_data->DisplaySize.x, 0.0f, 0.0f, 0.0f,
			0.0f, (flip_y ? 2.0f : -2.0f) / draw_data->DisplaySize.y, 0.0f, 0.0f,
			0.0f,                            0.0f, depth_clip_zero_to_one ? 0.5f : -1.0f, 0.0f,
							   -(2 * draw_data->DisplayPos.x + draw_data->DisplaySize.x + (adjust_half_pixel ? 1.0f : 0.0f)) / draw_data->DisplaySize.x,
			(flip_y ? -1 : 1) * (2 * draw_data->DisplayPos.y + draw_data->DisplaySize.y + (adjust_half_pixel ? 1.0f : 0.0f)) / draw_data->DisplaySize.y, depth_clip_zero_to_one ? 0.5f : 0.0f, 1.0f,
		},
		_hdr_overlay_overwrite_color_space != api::color_space::unknown ? _hdr_overlay_overwrite_color_space : _back_buffer_color_space,
		_hdr_overlay_brightness
	};

	const bool has_combined_sampler_and_view = _device->check_capability(api::device_caps::sampler_with_resource_view);

	cmd_list->push_constants(api::shader_stage::vertex | api::shader_stage::pixel, _imgui_pipeline_layout, has_combined_sampler_and_view ? 1 : 2, 0, (_renderer_id != 0x9000 ? sizeof(push_constants) : sizeof(push_constants.ortho_projection)) / 4, &push_constants);
	if (!has_combined_sampler_and_view)
		cmd_list->push_descriptors(api::shader_stage::pixel, _imgui_pipeline_layout, 0, api::descriptor_table_update { {}, 0, 0, 1, api::descriptor_type::sampler, &_imgui_sampler_state });

	int vtx_offset = 0, idx_offset = 0;
	for (int n = 0; n < draw_data->CmdListsCount; ++n)
	{
		const ImDrawList *const draw_list = draw_data->CmdLists[n];

		for (const ImDrawCmd &cmd : draw_list->CmdBuffer)
		{
			if (cmd.UserCallback != nullptr)
			{
				cmd.UserCallback(draw_list, &cmd);
				continue;
			}

			const api::rect scissor_rect = {
				static_cast<int32_t>(cmd.ClipRect.x - draw_data->DisplayPos.x),
				flip_y ? static_cast<int32_t>(_height - cmd.ClipRect.w + draw_data->DisplayPos.y) : static_cast<int32_t>(cmd.ClipRect.y - draw_data->DisplayPos.y),
				static_cast<int32_t>(cmd.ClipRect.z - draw_data->DisplayPos.x),
				flip_y ? static_cast<int32_t>(_height - cmd.ClipRect.y + draw_data->DisplayPos.y) : static_cast<int32_t>(cmd.ClipRect.w - draw_data->DisplayPos.y)
			};

			cmd_list->bind_scissor_rects(0, 1, &scissor_rect);

			const api::resource_view srv = { cmd.GetTexID() };
			if (has_combined_sampler_and_view)
			{
				api::sampler_with_resource_view sampler_and_view = { _imgui_sampler_state, srv };
				cmd_list->push_descriptors(api::shader_stage::pixel, _imgui_pipeline_layout, 0, api::descriptor_table_update { {}, 0, 0, 1, api::descriptor_type::sampler_with_resource_view, &sampler_and_view });
			}
			else
			{
				cmd_list->push_descriptors(api::shader_stage::pixel, _imgui_pipeline_layout, 1, api::descriptor_table_update { {}, 0, 0, 1, api::descriptor_type::shader_resource_view, &srv });
			}

			cmd_list->draw_indexed(cmd.ElemCount, 1, cmd.IdxOffset + idx_offset, cmd.VtxOffset + vtx_offset, 0);
		}

		idx_offset += draw_list->IdxBuffer.Size;
		vtx_offset += draw_list->VtxBuffer.Size;
	}

	cmd_list->end_render_pass();

#ifndef NDEBUG
	cmd_list->end_debug_event();
#endif
}
void reshade::runtime::destroy_imgui_resources()
{
	ImFontAtlas *const atlas = _imgui_context->IO.Fonts;
	atlas->Clear();

	// Have to rebuild font atlas next time it is used again, since it is being destroyed here
	_rebuild_font_atlas = true;

	for (ImTextureData *const texture_data : _imgui_context->PlatformIO.Textures)
	{
		if (texture_data->Status == ImTextureStatus_Destroyed || (texture_data->Status == ImTextureStatus_WantCreate && !texture_data->WantDestroyNextFrame))
			continue;

		assert(texture_data->RefCount == 1);

		const auto imgui_srv = api::resource_view { texture_data->GetTexID() };
		const auto imgui_tex = _device->get_resource_from_view(imgui_srv);

		_device->destroy_resource_view(imgui_srv);
		_device->destroy_resource(imgui_tex);

		texture_data->SetTexID(ImTextureID_Invalid);
		texture_data->SetStatus(ImTextureStatus_Destroyed);
	}

	// Remove texture from font atlas, since it was destroyed among all texture above
	atlas->TexList.clear_delete();
	atlas->TexData = nullptr;
	// Also remove from the platform texture list, so that the now deleted font atlas texture data is not accessed again
	_imgui_context->PlatformIO.Textures.clear();

	for (size_t i = 0; i < std::size(_imgui_vertices); ++i)
	{
		_device->destroy_resource(_imgui_indices[i]);
		_imgui_indices[i] = {};
		_imgui_num_indices[i] = 0;
		_device->destroy_resource(_imgui_vertices[i]);
		_imgui_vertices[i] = {};
		_imgui_num_vertices[i] = 0;
	}

	_device->destroy_sampler(_imgui_sampler_state);
	_imgui_sampler_state = {};
	_device->destroy_pipeline(_imgui_pipeline);
	_imgui_pipeline = {};
	_device->destroy_pipeline_layout(_imgui_pipeline_layout);
	_imgui_pipeline_layout = {};
}

bool reshade::runtime::open_overlay(bool open, api::input_source source)
{
#if RESHADE_ADDON
	if (invoke_addon_event<addon_event::reshade_open_overlay>(this, open, source))
		return false;
#endif

	_show_overlay = open;

	if (open)
		_imgui_context->NavInputSource = static_cast<ImGuiInputSource>(source);

	return true;
}

#endif
