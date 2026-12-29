#include "PCH.h"

#include "I18n.h"
#include "Settings.h"

namespace
{
	using namespace VE::I18n;

	bool g_systemChinese = false;

	constexpr const char* kChinese[static_cast<int>(Str::Count)] = {
		"胜利谢幕 · SMF 设置",
		"菜单语言",
		"默认(系统)",
		"中文",
		"English",
		"常规",
		"启用胜利谢幕",
		"追随者同样生效",
		"被人形击杀时播放击杀者谢幕",
		"音乐与前奏识别",
		"当前曲目",
		"无 SNDR 槽位（见提示）",
		"上一首",
		"下一首",
		"自动识别前奏结束点",
		"前奏兜底时长(秒)",
		"最早前奏(秒)",
		"最晚前奏(秒)",
		"自动估算 BPM",
		"音乐音量",
		"重新扫描音乐",
		"终结回放与镜头",
		"单段回放时长(秒)",
		"段间转场特效",
		"节拍晃动强度",
		"推拉镜头强度",
		"镜头环绕速度",
		"续舞热键(F1~F18)",
		"舞蹈",
		"使用移植舞蹈库",
		"随机舞蹈(不连续重复)",
		"指定舞蹈序号(0=随机)",
		"保存设置到 INI",
		"已保存",
		"识别: 前奏 %.2fs / 总长 %.2fs / %.0f BPM / 置信度 %.2f",
	};

	constexpr const char* kEnglish[static_cast<int>(Str::Count)] = {
		"VictoryEncore - SMF Settings",
		"Menu Language",
		"Default (System)",
		"CHINESE",
		"ENGLISH",
		"General",
		"Enable VictoryEncore",
		"Apply to Followers",
		"Killer Showcase on Humanoid Player Death",
		"Music & Intro Detection",
		"Current Track",
		"No SNDR slot (see notes)",
		"Previous",
		"Next",
		"Auto-detect Intro End",
		"Fallback Intro (s)",
		"Min Intro (s)",
		"Max Intro (s)",
		"Auto BPM",
		"Music Volume",
		"Rescan Music",
		"Montage & Camera",
		"Kill Segment (s)",
		"Segment Transitions",
		"Beat Shake",
		"Dolly Zoom",
		"Camera Orbit",
		"Encore Key (F1-F18)",
		"Dance",
		"Use Ported Dance Library",
		"Random Dance (no repeat)",
		"Dance Index (0=Random)",
		"Save Settings to INI",
		"Saved",
		"Cue: intro %.2fs / len %.2fs / %.0f BPM / conf %.2f",
	};
}

namespace VE
{
	namespace I18n
	{
		void SetSystemChinese(bool a_chinese)
		{
			g_systemChinese = a_chinese;
		}

		bool IsChinese()
		{
			const int lang = Settings::Get().menuLanguage;
			if (lang == 1) return true;
			if (lang == 2) return false;
			return g_systemChinese;
		}

		const char* T(Str a_key)
		{
			const auto idx = static_cast<int>(a_key);
			if (idx < 0 || idx >= static_cast<int>(Str::Count)) {
				return "";
			}
			return IsChinese() ? kChinese[idx] : kEnglish[idx];
		}
	}
}
