#pragma once

#include <string>
#include <vector>

namespace VE
{
	struct DanceEntry
	{
		int         token{ 0 };
		std::string title{};
		float       duration{ 0.0f };
		std::string submod{};
	};

	class DanceLibrary
	{
	public:
		static DanceLibrary& Get();
		void Load();

		[[nodiscard]] const std::vector<DanceEntry>& Entries() const noexcept { return entries; }
		[[nodiscard]] const DanceEntry* ByToken(int a_token) const;
		[[nodiscard]] const DanceEntry* PickSequential(std::size_t& a_cursor) const;
		[[nodiscard]] const DanceEntry* PickRandom(int a_excludeToken = 0) const;

	private:
		std::vector<DanceEntry> entries{};
	};
}
