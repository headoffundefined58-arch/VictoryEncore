#pragma once

#include <string>
#include <vector>

namespace VE
{
	struct DanceEntry
	{
		int         token{ 0 };     // FNIS event number (lda001 -> 1), stable menu ID
		std::string title{};        // Display name without extension
		std::string event{};        // Animation graph event, e.g. "lda001"
		std::string music{};        // Optional associated LDA music filename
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
