#include "PCH.h"

#include "LDAAudio.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

#pragma comment(lib, "winmm.lib")

namespace
{
	std::uint16_t U16(const std::uint8_t* p)
	{
		return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
	}

	std::uint32_t U32(const std::uint8_t* p)
	{
		return static_cast<std::uint32_t>(p[0]) |
		       (static_cast<std::uint32_t>(p[1]) << 8) |
		       (static_cast<std::uint32_t>(p[2]) << 16) |
		       (static_cast<std::uint32_t>(p[3]) << 24);
	}
}

namespace VE
{
	LDAAudio& LDAAudio::Get()
	{
		static LDAAudio instance;
		return instance;
	}

	bool LDAAudio::Load(const std::string& a_path)
	{
		Stop();
		file = a_path;
		pcm.clear();
		duration = 0.0f;
		readOffset = 0;

		std::ifstream f(a_path, std::ios::binary);
		if (!f.is_open()) {
			f.open("..\\" + a_path, std::ios::binary);
		}
		if (!f.is_open()) {
			spdlog::error("[VictoryEncore] song WAV not readable: '{}'", a_path);
			return false;
		}
		const std::vector<std::uint8_t> raw{ std::istreambuf_iterator<char>(f),
			std::istreambuf_iterator<char>() };
		if (raw.size() < 44 || std::string(reinterpret_cast<const char*>(raw.data()), 4) != "RIFF" ||
			std::string(reinterpret_cast<const char*>(raw.data() + 8), 4) != "WAVE") {
			spdlog::error("[VictoryEncore] invalid RIFF/WAVE: '{}'", a_path);
			return false;
		}

		std::uint16_t format = 0;
		std::size_t dataOff = 0;
		std::size_t dataSize = 0;
		std::size_t off = 12;
		while (off + 8 <= raw.size()) {
			const std::uint8_t* h = raw.data() + off;
			const std::string id(reinterpret_cast<const char*>(h), 4);
			const auto size = U32(h + 4);
			const std::size_t body = off + 8;
			if (body + size > raw.size()) {
				break;
			}
			if (id == "fmt " && size >= 16) {
				format = U16(h + 8);
				channels = U16(h + 10);
				sampleRate = static_cast<int>(U32(h + 12));
				blockAlign = U16(h + 20);
				const auto bits = U16(h + 22);
				if (format != 1 || bits != 16 || channels < 1 || channels > 2 ||
					sampleRate < 8000 || sampleRate > 192000) {
					spdlog::error("[VictoryEncore] song WAV is not PCM16 mono/stereo: '{}'", a_path);
					return false;
				}
			} else if (id == "data") {
				dataOff = body;
				dataSize = size;
				break;
			}
			off = body + size + (size & 1u);
		}
		if (format != 1 || dataOff == 0 || dataSize == 0 || dataOff + dataSize > raw.size()) {
			spdlog::error("[VictoryEncore] song WAV missing fmt/data: '{}'", a_path);
			return false;
		}
		pcm.assign(raw.begin() + dataOff, raw.begin() + dataOff + dataSize);
		const float bytesPerSec = static_cast<float>(sampleRate) * blockAlign;
		duration = bytesPerSec > 0.0f ? static_cast<float>(pcm.size()) / bytesPerSec : 0.0f;
		spdlog::info("[VictoryEncore] LDA audio loaded: '{}' {:.2f}s {}Hz {}ch",
			a_path, duration, sampleRate, channels);
		return true;
	}

	void LDAAudio::ReleaseDevice()
	{
		for (auto& b : buffers) {
			if (b.submitted && device) {
				::waveOutUnprepareHeader(device, &b.header, sizeof(b.header));
			}
			b.submitted = false;
		}
		buffers.clear();
		if (device) {
			::waveOutClose(device);
			device = nullptr;
		}
	}

	void LDAAudio::Stop()
	{
		if (device) {
			::waveOutReset(device);
		}
		ReleaseDevice();
		active = false;
		readOffset = 0;
		startOffset = 0.0f;
	}

	bool LDAAudio::Refill(Buffer& a_buffer)
	{
		if (readOffset >= pcm.size()) {
			return false;
		}
		const std::size_t remaining = pcm.size() - readOffset;
		const std::size_t count = std::min(a_buffer.data.size(), remaining);
		std::memcpy(a_buffer.data.data(), pcm.data() + readOffset, count);
		if (count < a_buffer.data.size()) {
			std::memset(a_buffer.data.data() + count, 0, a_buffer.data.size() - count);
		}
		readOffset += count;
		a_buffer.header.dwBufferLength = static_cast<DWORD>(a_buffer.data.size());
		a_buffer.header.dwFlags = 0;
		if (::waveOutPrepareHeader(device, &a_buffer.header, sizeof(a_buffer.header)) != MMSYSERR_NOERROR) {
			return false;
		}
		a_buffer.submitted = true;
		return ::waveOutWrite(device, &a_buffer.header, sizeof(a_buffer.header)) == MMSYSERR_NOERROR;
	}

	bool LDAAudio::Play(float a_volume)
	{
		Stop();
		volume = std::clamp(a_volume, 0.0f, 1.0f);
		if (pcm.empty()) {
			return false;
		}
		WAVEFORMATEX wfx{};
		wfx.wFormatTag = WAVE_FORMAT_PCM;
		wfx.nChannels = static_cast<WORD>(channels);
		wfx.nSamplesPerSec = static_cast<DWORD>(sampleRate);
		wfx.wBitsPerSample = 16;
		wfx.nBlockAlign = static_cast<WORD>(blockAlign);
		wfx.nAvgBytesPerSec = static_cast<DWORD>(sampleRate) * blockAlign;
		wfx.cbSize = 0;

		if (::waveOutOpen(&device, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
			if (::waveOutOpen(&device, 0, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
				spdlog::error("[VictoryEncore] waveOutOpen failed");
				return false;
			}
		}
		const WORD v = static_cast<WORD>(std::lround(volume * 65535.0f));
		::waveOutSetVolume(device, static_cast<DWORD>(v) | (static_cast<DWORD>(v) << 16));

		const std::size_t chunk = static_cast<std::size_t>(sampleRate) * blockAlign / 5; // 0.2 s
		buffers.resize(4);
		for (auto& b : buffers) {
			b.data.assign(chunk, 0);
			b.header = WAVEHDR{};
			b.header.lpData = b.data.data();
			b.header.dwBufferLength = static_cast<DWORD>(b.data.size());
			b.submitted = false;
			if (!Refill(b)) {
				ReleaseDevice();
				return false;
			}
		}
		active = true;
		readOffset = std::min(buffers.size() * chunk, pcm.size());
		startOffset = 0.0f;
		startedAt = std::chrono::steady_clock::now();
		return true;
	}

	void LDAAudio::Update()
	{
		if (!active || !device) {
			return;
		}
		for (auto& b : buffers) {
			if (b.submitted && (b.header.dwFlags & WHDR_DONE) != 0) {
				::waveOutUnprepareHeader(device, &b.header, sizeof(b.header));
				b.submitted = false;
				if (!Refill(b)) {
					break;
				}
			}
		}
	}

	void LDAAudio::SetVolume(float a_volume)
	{
		volume = std::clamp(a_volume, 0.0f, 1.0f);
		if (device) {
			const WORD v = static_cast<WORD>(std::lround(volume * 65535.0f));
			::waveOutSetVolume(device, static_cast<DWORD>(v) | (static_cast<DWORD>(v) << 16));
		}
	}

	float LDAAudio::Position() const noexcept
	{
		if (!active || !device) {
			return startOffset;
		}
		// Actual played position from the waveOut device. The queued 0.2 s
		// buffers sit ahead of the speaker, so wall-clock time since Play()
		// led the audible music by up to the whole buffer queue (the dance
		// clock ran early). TIME_BYTES reports what has really been played.
		MMTIME mm{};
		mm.wType = TIME_BYTES;
		if (::waveOutGetPosition(device, &mm, sizeof(mm)) == MMSYSERR_NOERROR &&
			mm.wType == TIME_BYTES) {
			const float bytesPerSec = static_cast<float>(sampleRate) * static_cast<float>(blockAlign);
			const float played = bytesPerSec > 0.0f
				? static_cast<float>(mm.u.cb) / bytesPerSec : 0.0f;
			return (std::clamp)(startOffset + played, 0.0f, duration);
		}
		const auto elapsed = std::chrono::duration<float>(
			std::chrono::steady_clock::now() - startedAt).count();
		return (std::clamp)(startOffset + elapsed, 0.0f, duration);
	}
}
