#include "PCH.h"

#include "ScreenReplay.h"
#include "Platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

// Screen-space fatal-blow replay.
//
// A ring buffer of the last ~7 s of rendered frames is recorded on the render
// thread inside the IDXGISwapChain::Present hook (GPU downscale to 384x216,
// read back at 30 fps). During combat the game thread marks the winning
// side's lethal attack / killmove window (QPC timestamps); once its end has
// been recorded the render thread freezes exactly those frames as the replay
// clip. When the victory encore triggers, the clip is shown over a fully
// darkened screen (hiding the dancers) for the whole intro, mapped so its
// on-screen duration equals the intro duration. At intro end the overlay is
// removed and the normal (lit, camera-on-dancer) view resumes.
namespace
{
	constexpr UINT kCapW = 384;
	constexpr UINT kCapH = 216;
	constexpr std::size_t kFrameBytes = static_cast<std::size_t>(kCapW) * kCapH * 4;
	constexpr int kRingFrames = 210; // ~7 s at 30 fps
	constexpr double kFallbackSeconds = 2.5;
	constexpr double kCaptureInterval = 1.0 / 30.0;

	using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
	PresentFn g_originalPresent{ nullptr };
	std::atomic<bool> g_hooked{ false };

	// ---- game-thread <-> render-thread state -----------------------------
	std::atomic<int>   g_mode{ 0 };          // 0 = record, 1 = darkened replay overlay
	std::atomic<float> g_introDur{ 1.0f };
	std::atomic<float> g_playT{ 0.0f };
	std::atomic<float> g_clipSecondsPub{ 0.0f };
	std::atomic<bool>  g_clipReadyPub{ false };

	double NowSeconds()
	{
		static const double freq = [] {
			LARGE_INTEGER f{};
			::QueryPerformanceFrequency(&f);
			return static_cast<double>(f.QuadPart);
		}();
		LARGE_INTEGER c{};
		::QueryPerformanceCounter(&c);
		return static_cast<double>(c.QuadPart) / freq;
	}

	// ---- ring buffer (owned by the render thread) -------------------------
	std::vector<std::uint8_t> g_ring;
	int                       g_ringNext{ 0 };
	int                       g_ringCount{ 0 };
	double                    g_ringTimes[kRingFrames]{};
	double                    g_lastCapture{ 0.0 };

	// ---- fatal-blow request (written by game thread, read by render) ------
	std::mutex  g_reqMutex;
	std::uint64_t g_reqGen{ 0 };
	bool        g_reqActive{ false };
	bool        g_reqTaken{ false };
	double      g_reqStart{ 0.0 };
	double      g_reqEnd{ 0.0 };
	std::string g_reqLabel{};

	// ---- frozen clip (owned by the render thread) -------------------------
	struct FatalClip
	{
		bool                 ready{ false };
		std::vector<std::uint8_t> data{};  // count * kFrameBytes (RGBA8)
		std::vector<double>  rel{};        // seconds from the first frame
		double               length{ 0.0 };
		int                  count{ 0 };
	};
	FatalClip g_fatal{};

	struct ParamsCb
	{
		float rect[4];    // x0, y0, x1, y1 (NDC; y0 = top)
		float uv[4];      // u0, v0, u1, v1
		float color[4];   // rgb multiply, a
	};

	struct Pipeline
	{
		ID3D11Device*             device{ nullptr };
		ID3D11DeviceContext*      context{ nullptr };
		ID3D11Texture2D*          bbSource{ nullptr };
		ID3D11ShaderResourceView* bbSourceSRV{ nullptr };
		DXGI_FORMAT               bbFormat{ DXGI_FORMAT_UNKNOWN };
		UINT                      bbWidth{ 0 };
		UINT                      bbHeight{ 0 };
		UINT                      bbSamples{ 1 };
		ID3D11Texture2D*          smallRT{ nullptr };
		ID3D11RenderTargetView*   smallRTV{ nullptr };
		ID3D11Texture2D*          smallStaging{ nullptr };
		ID3D11Texture2D*          videoTex{ nullptr };
		ID3D11ShaderResourceView* videoSRV{ nullptr };
		ID3D11Texture2D*          whiteTex{ nullptr };
		ID3D11ShaderResourceView* whiteSRV{ nullptr };
		ID3D11VertexShader*       vs{ nullptr };
		ID3D11PixelShader*        ps{ nullptr };
		ID3D11Buffer*             cb{ nullptr };
		ID3D11BlendState*         blend{ nullptr };
		ID3D11SamplerState*       sampler{ nullptr };
		ID3D11RasterizerState*    raster{ nullptr };
		ID3D11DepthStencilState*  depthOff{ nullptr };
		bool                      ok{ false };
		int                       uploadedFrame{ -1 };
		double                    lastInitAttempt{ -100.0 };
	};

	Pipeline g_pl{};
	int      g_seenMode{ 0 };   // render-thread mirror of g_mode
	bool     g_fallbackTried{ false };
	std::uint64_t g_seenGen{ 0 };

	const char* kShaderSrc = R"(
cbuffer Params : register(b0)
{
	float4 gRect;
	float4 gUvRect;
	float4 gColor;
};
struct VSOut
{
	float4 pos : SV_POSITION;
	float2 uv  : TEXCOORD0;
};
VSOut VSMain(uint id : SV_VertexID)
{
	float2 c[6] = {
		float2(0, 0), float2(1, 0), float2(0, 1),
		float2(1, 0), float2(1, 1), float2(0, 1)
	};
	float2 t = c[id];
	VSOut o;
	o.pos = float4(lerp(gRect.xy, gRect.zw, t), 0.0, 1.0);
	o.uv = lerp(gUvRect.xy, gUvRect.zw, t);
	return o;
}
Texture2D<float4> gTex : register(t0);
SamplerState gSamp : register(s0);
float4 PSMain(VSOut i) : SV_Target
{
	float4 c = gTex.Sample(gSamp, i.uv);
	return float4(c.rgb * gColor.rgb, c.a * gColor.a);
}
)";

	void ReleasePipeline()
	{
		auto rel = [](auto*& p) {
			if (p) {
				p->Release();
				p = nullptr;
			}
		};
		rel(g_pl.vs);
		rel(g_pl.ps);
		rel(g_pl.cb);
		rel(g_pl.blend);
		rel(g_pl.sampler);
		rel(g_pl.raster);
		rel(g_pl.depthOff);
		rel(g_pl.whiteSRV);
		rel(g_pl.whiteTex);
		rel(g_pl.videoSRV);
		rel(g_pl.videoTex);
		rel(g_pl.smallRTV);
		rel(g_pl.smallRT);
		rel(g_pl.smallStaging);
		rel(g_pl.bbSourceSRV);
		rel(g_pl.bbSource);
		if (g_pl.context) {
			g_pl.context->Release();
			g_pl.context = nullptr;
		}
		if (g_pl.device) {
			g_pl.device->Release();
			g_pl.device = nullptr;
		}
		g_pl.ok = false;
		g_pl.uploadedFrame = -1;
		g_pl.bbWidth = 0;
		g_pl.bbHeight = 0;
		g_pl.bbFormat = DXGI_FORMAT_UNKNOWN;
		g_pl.bbSamples = 1;
	}

	bool InitPipeline(ID3D11Device* a_device)
	{
		if (!a_device) return false;
		ReleasePipeline();
		g_pl.device = a_device;
		g_pl.device->AddRef();
		a_device->GetImmediateContext(&g_pl.context);
		if (!g_pl.context) {
			ReleasePipeline();
			return false;
		}
		auto* dev = g_pl.device;

		ID3DBlob* vsBlob = nullptr;
		ID3DBlob* psBlob = nullptr;
		ID3DBlob* errBlob = nullptr;
		HRESULT hr = ::D3DCompile(kShaderSrc, std::strlen(kShaderSrc), "VictoryEncoreReplay",
			nullptr, nullptr, "VSMain", "vs_4_0", 0, 0, &vsBlob, &errBlob);
		if (errBlob) errBlob->Release();
		errBlob = nullptr;
		if (FAILED(hr) || !vsBlob) {
			spdlog::warn("[VictoryEncore] replay shader (VS) compile failed hr=0x{:08X}", static_cast<unsigned>(hr));
			ReleasePipeline();
			return false;
		}
		hr = ::D3DCompile(kShaderSrc, std::strlen(kShaderSrc), "VictoryEncoreReplay",
			nullptr, nullptr, "PSMain", "ps_4_0", 0, 0, &psBlob, &errBlob);
		if (errBlob) errBlob->Release();
		if (FAILED(hr) || !psBlob) {
			vsBlob->Release();
			spdlog::warn("[VictoryEncore] replay shader (PS) compile failed hr=0x{:08X}", static_cast<unsigned>(hr));
			ReleasePipeline();
			return false;
		}
		hr = dev->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &g_pl.vs);
		if (SUCCEEDED(hr)) {
			hr = dev->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &g_pl.ps);
		}
		vsBlob->Release();
		psBlob->Release();
		if (FAILED(hr)) {
			ReleasePipeline();
			return false;
		}

		D3D11_BUFFER_DESC cbd{};
		cbd.ByteWidth = sizeof(ParamsCb);
		cbd.Usage = D3D11_USAGE_DEFAULT;
		cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		if (FAILED(dev->CreateBuffer(&cbd, nullptr, &g_pl.cb))) {
			ReleasePipeline();
			return false;
		}

		D3D11_BLEND_DESC bd{};
		bd.RenderTarget[0].BlendEnable = TRUE;
		bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
		bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
		bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
		bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
		bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
		bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		if (FAILED(dev->CreateBlendState(&bd, &g_pl.blend))) {
			ReleasePipeline();
			return false;
		}

		D3D11_SAMPLER_DESC sd{};
		sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
		sd.MaxLOD = D3D11_FLOAT32_MAX;
		if (FAILED(dev->CreateSamplerState(&sd, &g_pl.sampler))) {
			ReleasePipeline();
			return false;
		}

		D3D11_RASTERIZER_DESC rd{};
		rd.FillMode = D3D11_FILL_SOLID;
		rd.CullMode = D3D11_CULL_NONE;
		rd.DepthClipEnable = TRUE;
		if (FAILED(dev->CreateRasterizerState(&rd, &g_pl.raster))) {
			ReleasePipeline();
			return false;
		}

		D3D11_DEPTH_STENCIL_DESC ds{};
		ds.DepthEnable = FALSE;
		ds.StencilEnable = FALSE;
		if (FAILED(dev->CreateDepthStencilState(&ds, &g_pl.depthOff))) {
			ReleasePipeline();
			return false;
		}

		// Offscreen downsample target (384x216 RGBA8) + CPU readback staging.
		D3D11_TEXTURE2D_DESC td{};
		td.Width = kCapW;
		td.Height = kCapH;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		if (FAILED(dev->CreateTexture2D(&td, nullptr, &g_pl.smallRT)) ||
			FAILED(dev->CreateRenderTargetView(g_pl.smallRT, nullptr, &g_pl.smallRTV))) {
			ReleasePipeline();
			return false;
		}
		td.BindFlags = 0;
		td.Usage = D3D11_USAGE_STAGING;
		td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if (FAILED(dev->CreateTexture2D(&td, nullptr, &g_pl.smallStaging))) {
			ReleasePipeline();
			return false;
		}

		// CPU-written texture shown in the replay overlay.
		D3D11_TEXTURE2D_DESC vd{};
		vd.Width = kCapW;
		vd.Height = kCapH;
		vd.MipLevels = 1;
		vd.ArraySize = 1;
		vd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		vd.SampleDesc.Count = 1;
		vd.Usage = D3D11_USAGE_DYNAMIC;
		vd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		vd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(dev->CreateTexture2D(&vd, nullptr, &g_pl.videoTex)) ||
			FAILED(dev->CreateShaderResourceView(g_pl.videoTex, nullptr, &g_pl.videoSRV))) {
			ReleasePipeline();
			return false;
		}

		D3D11_TEXTURE2D_DESC wd{};
		wd.Width = 1;
		wd.Height = 1;
		wd.MipLevels = 1;
		wd.ArraySize = 1;
		wd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		wd.SampleDesc.Count = 1;
		wd.Usage = D3D11_USAGE_IMMUTABLE;
		wd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		std::uint8_t white[4] = { 255, 255, 255, 255 };
		D3D11_SUBRESOURCE_DATA wdata{};
		wdata.pSysMem = white;
		wdata.SysMemPitch = 4;
		if (FAILED(dev->CreateTexture2D(&wd, &wdata, &g_pl.whiteTex)) ||
			FAILED(dev->CreateShaderResourceView(g_pl.whiteTex, nullptr, &g_pl.whiteSRV))) {
			ReleasePipeline();
			return false;
		}

		g_pl.uploadedFrame = -1;
		g_pl.ok = true;
		return true;
	}

	bool EnsureBackbuffer(IDXGISwapChain* a_swap, ID3D11Texture2D** a_bbOut)
	{
		*a_bbOut = nullptr;
		ID3D11Texture2D* bb = nullptr;
		if (FAILED(a_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) || !bb) {
			return false;
		}
		D3D11_TEXTURE2D_DESC d{};
		bb->GetDesc(&d);
		if (!g_pl.bbSource || g_pl.bbWidth != d.Width || g_pl.bbHeight != d.Height ||
			g_pl.bbFormat != d.Format || g_pl.bbSamples != d.SampleDesc.Count) {
			if (g_pl.bbSourceSRV) {
				g_pl.bbSourceSRV->Release();
				g_pl.bbSourceSRV = nullptr;
			}
			if (g_pl.bbSource) {
				g_pl.bbSource->Release();
				g_pl.bbSource = nullptr;
			}
			D3D11_TEXTURE2D_DESC td{};
			td.Width = d.Width;
			td.Height = d.Height;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = d.Format;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			if (FAILED(g_pl.device->CreateTexture2D(&td, nullptr, &g_pl.bbSource)) ||
				FAILED(g_pl.device->CreateShaderResourceView(g_pl.bbSource, nullptr, &g_pl.bbSourceSRV))) {
				if (g_pl.bbSource) {
					g_pl.bbSource->Release();
					g_pl.bbSource = nullptr;
				}
				bb->Release();
				return false;
			}
			g_pl.bbWidth = d.Width;
			g_pl.bbHeight = d.Height;
			g_pl.bbFormat = d.Format;
			g_pl.bbSamples = d.SampleDesc.Count;
		}
		*a_bbOut = bb;
		return true;
	}

	void DrawQuad(ID3D11DeviceContext* a_ctx, float a_x0, float a_yTop, float a_x1, float a_yBottom,
		ID3D11ShaderResourceView* a_srv, float a_r, float a_g, float a_b, float a_a)
	{
		ParamsCb cb{};
		cb.rect[0] = a_x0;
		cb.rect[1] = a_yTop;
		cb.rect[2] = a_x1;
		cb.rect[3] = a_yBottom;
		cb.uv[0] = 0.0f;
		cb.uv[1] = 0.0f;
		cb.uv[2] = 1.0f;
		cb.uv[3] = 1.0f;
		cb.color[0] = a_r;
		cb.color[1] = a_g;
		cb.color[2] = a_b;
		cb.color[3] = a_a;
		a_ctx->UpdateSubresource(g_pl.cb, 0, nullptr, &cb, 0, 0);
		ID3D11Buffer* cbs[1] = { g_pl.cb };
		a_ctx->VSSetConstantBuffers(0, 1, cbs);
		a_ctx->PSSetConstantBuffers(0, 1, cbs);
		a_ctx->PSSetShaderResources(0, 1, &a_srv);
		a_ctx->Draw(6, 0);
	}

	// Downsamples the current back buffer into the 384x216 capture target and
	// copies it into the ring buffer.
	void CaptureFrame(IDXGISwapChain* a_swap, double a_now)
	{
		if (!g_pl.ok || !a_swap) return;
		ID3D11Texture2D* bb = nullptr;
		if (!EnsureBackbuffer(a_swap, &bb)) return;
		auto* ctx = g_pl.context;
		if (g_pl.bbSamples > 1) {
			ctx->ResolveSubresource(g_pl.bbSource, 0, bb, 0, g_pl.bbFormat);
		} else {
			ctx->CopyResource(g_pl.bbSource, bb);
		}
		bb->Release();

		ID3D11RenderTargetView* rtv = g_pl.smallRTV;
		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		D3D11_VIEWPORT vp{};
		vp.Width = static_cast<float>(kCapW);
		vp.Height = static_cast<float>(kCapH);
		vp.MaxDepth = 1.0f;
		ctx->RSSetViewports(1, &vp);
		ctx->RSSetState(g_pl.raster);
		ctx->OMSetDepthStencilState(g_pl.depthOff, 0);
		ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
		ctx->IASetInputLayout(nullptr);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(g_pl.vs, nullptr, 0);
		ctx->PSSetShader(g_pl.ps, nullptr, 0);
		ID3D11SamplerState* samp = g_pl.sampler;
		ctx->PSSetSamplers(0, 1, &samp);
		DrawQuad(ctx, -1.0f, 1.0f, 1.0f, -1.0f, g_pl.bbSourceSRV, 1.0f, 1.0f, 1.0f, 1.0f);
		ID3D11ShaderResourceView* nullSrv = nullptr;
		ctx->PSSetShaderResources(0, 1, &nullSrv);
		ctx->OMSetRenderTargets(0, nullptr, nullptr);
		ctx->CopyResource(g_pl.smallStaging, g_pl.smallRT);

		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (SUCCEEDED(ctx->Map(g_pl.smallStaging, 0, D3D11_MAP_READ, 0, &mapped)) && mapped.pData) {
			if (g_ring.size() != static_cast<std::size_t>(kRingFrames) * kFrameBytes) {
				g_ring.assign(static_cast<std::size_t>(kRingFrames) * kFrameBytes, 0);
				g_ringNext = 0;
				g_ringCount = 0;
			}
			std::uint8_t* dst = g_ring.data() + static_cast<std::size_t>(g_ringNext) * kFrameBytes;
			const auto* src = static_cast<const std::uint8_t*>(mapped.pData);
			if (mapped.RowPitch == kCapW * 4) {
				std::memcpy(dst, src, kFrameBytes);
			} else {
				for (UINT y = 0; y < kCapH; ++y) {
					std::memcpy(dst + static_cast<std::size_t>(y) * kCapW * 4,
						src + static_cast<std::size_t>(y) * mapped.RowPitch, kCapW * 4);
				}
			}
			g_ringTimes[g_ringNext] = a_now;
			g_ringNext = (g_ringNext + 1) % kRingFrames;
			if (g_ringCount < kRingFrames) ++g_ringCount;
			ctx->Unmap(g_pl.smallStaging, 0);
		}
	}

	void ReleaseFatalClip()
	{
		g_fatal = FatalClip{};
		g_pl.uploadedFrame = -1;
		g_clipReadyPub.store(false, std::memory_order_release);
		g_clipSecondsPub.store(0.0f, std::memory_order_release);
	}

	// Copies the ring frames whose timestamps fall inside [a_start, a_end]
	// into the frozen clip (independent of the ring, which keeps rotating).
	bool FreezeRingRange(double a_start, double a_end, const char* a_reason)
	{
		if (g_ringCount < 2 || g_ring.size() != static_cast<std::size_t>(kRingFrames) * kFrameBytes) {
			spdlog::warn("[VictoryEncore] replay clip unavailable: frame ring is empty ({})", a_reason);
			return false;
		}
		const int firstStored = (g_ringCount == kRingFrames) ? g_ringNext : 0;
		std::vector<int> picked;
		picked.reserve(static_cast<std::size_t>(g_ringCount));
		for (int i = 0; i < g_ringCount; ++i) {
			const int idx = (firstStored + i) % kRingFrames;
			const double t = g_ringTimes[idx];
			if (t + 1e-6 < a_start || t - 1e-6 > a_end) continue;
			picked.push_back(idx);
		}
		if (picked.size() < 2) {
			spdlog::warn("[VictoryEncore] replay clip: no frames in [{:.2f}, {:.2f}]s ({} frame(s))",
				a_start, a_end, picked.size());
			return false;
		}
		const double t0 = g_ringTimes[picked.front()];
		const double t1 = g_ringTimes[picked.back()];
		ReleaseFatalClip();
		g_fatal.data.assign(picked.size() * kFrameBytes, 0);
		g_fatal.rel.assign(picked.size(), 0.0);
		for (std::size_t i = 0; i < picked.size(); ++i) {
			std::memcpy(g_fatal.data.data() + i * kFrameBytes,
				g_ring.data() + static_cast<std::size_t>(picked[i]) * kFrameBytes, kFrameBytes);
			g_fatal.rel[i] = g_ringTimes[picked[i]] - t0;
		}
		g_fatal.count = static_cast<int>(picked.size());
		g_fatal.length = (std::max)(0.05, t1 - t0);
		g_fatal.ready = true;
		g_pl.uploadedFrame = -1;
		g_clipSecondsPub.store(static_cast<float>(g_fatal.length), std::memory_order_release);
		g_clipReadyPub.store(true, std::memory_order_release);
		spdlog::info("[VictoryEncore] replay clip frozen ({}): {} frames / {:.2f}s "
		             "[{:.2f}, {:.2f}]s",
			a_reason, g_fatal.count, g_fatal.length, a_start, a_end);
		return true;
	}

	// Render thread: drop stale clips on a new request / clear, and freeze the
	// pending fatal-blow window as soon as its end time has been rendered.
	void PollFatalClip(double a_now)
	{
		bool build = false;
		bool drop = false;
		double s = 0.0;
		double e = 0.0;
		std::string label;
		{
			std::scoped_lock lock(g_reqMutex);
			if (g_reqGen != g_seenGen) {
				g_seenGen = g_reqGen;
				drop = true;
			}
			if (g_reqActive && !g_reqTaken && a_now >= g_reqEnd) {
				g_reqTaken = true;
				build = true;
				s = g_reqStart;
				e = g_reqEnd;
				label = g_reqLabel;
			}
		}
		if (drop || build) {
			if (g_fatal.ready) ReleaseFatalClip();
		}
		if (build && !g_fatal.ready) {
			FreezeRingRange(s, e, label.empty() ? "fatal blow" : label.c_str());
		}
	}

	bool HasUnfrozenRequest()
	{
		std::scoped_lock lock(g_reqMutex);
		return g_reqActive && !g_reqTaken;
	}

	void UploadFatalFrame(int a_index)
	{
		if (a_index < 0 || a_index >= g_fatal.count) return;
		if (a_index == g_pl.uploadedFrame) return;
		if (g_fatal.data.size() < static_cast<std::size_t>(a_index + 1) * kFrameBytes) return;
		auto* ctx = g_pl.context;
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (SUCCEEDED(ctx->Map(g_pl.videoTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)) && mapped.pData) {
			const std::uint8_t* src = g_fatal.data.data() + static_cast<std::size_t>(a_index) * kFrameBytes;
			auto* dst = static_cast<std::uint8_t*>(mapped.pData);
			for (UINT y = 0; y < kCapH; ++y) {
				std::memcpy(dst + static_cast<std::size_t>(y) * mapped.RowPitch,
					src + static_cast<std::size_t>(y) * kCapW * 4, kCapW * 4);
			}
			ctx->Unmap(g_pl.videoTex, 0);
			g_pl.uploadedFrame = a_index;
		}
	}

	// Opaque darkened stage (hides the dancers) + the fatal-blow replay inset.
	// The clip is mapped across the whole intro: its on-screen span equals the
	// intro duration, slowed down when shorter (never sped up: a clip longer
	// than the intro is trimmed from its head so its final blow stays).
	void DrawOverlay(IDXGISwapChain* a_swap)
	{
		if (!g_pl.ok || !a_swap) return;
		ID3D11Texture2D* bb = nullptr;
		if (!EnsureBackbuffer(a_swap, &bb)) return;
		ID3D11RenderTargetView* bbRTV = nullptr;
		const HRESULT hr = g_pl.device->CreateRenderTargetView(bb, nullptr, &bbRTV);
		bb->Release();
		if (FAILED(hr) || !bbRTV) return;

		auto* ctx = g_pl.context;
		const float W = static_cast<float>(g_pl.bbWidth);
		const float H = static_cast<float>(g_pl.bbHeight);

		ctx->OMSetRenderTargets(1, &bbRTV, nullptr);
		D3D11_VIEWPORT vp{};
		vp.Width = W;
		vp.Height = H;
		vp.MaxDepth = 1.0f;
		ctx->RSSetViewports(1, &vp);
		ctx->RSSetState(g_pl.raster);
		ctx->OMSetDepthStencilState(g_pl.depthOff, 0);
		ctx->OMSetBlendState(g_pl.blend, nullptr, 0xFFFFFFFFu);
		ctx->IASetInputLayout(nullptr);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(g_pl.vs, nullptr, 0);
		ctx->PSSetShader(g_pl.ps, nullptr, 0);
		ID3D11SamplerState* samp = g_pl.sampler;
		ctx->PSSetSamplers(0, 1, &samp);

		// 1. Full black: the stage stays dark during the intro so the
		//    dancers underneath are completely hidden.
		DrawQuad(ctx, -1.0f, 1.0f, 1.0f, -1.0f, g_pl.whiteSRV, 0.0f, 0.0f, 0.0f, 1.0f);

		// 2. Fatal-blow replay inset, mapped onto the whole intro span.
		if (g_fatal.ready && g_fatal.count > 0) {
			const float introDur = (std::max)(0.05f, g_introDur.load(std::memory_order_relaxed));
			const float playT = (std::min)((std::max)(g_playT.load(std::memory_order_relaxed), 0.0f), introDur);
			const double clipLen = g_fatal.length;
			const double startOffset = clipLen > introDur ? clipLen - introDur : 0.0;
			const double span = clipLen - startOffset; // <= introDur
			double t = startOffset + static_cast<double>(playT) * (span / introDur);
			t = (std::clamp)(t, 0.0, clipLen);
			const auto it = std::upper_bound(g_fatal.rel.begin(), g_fatal.rel.end(), t + 1e-6);
			int frame = static_cast<int>(it - g_fatal.rel.begin()) - 1;
			if (frame < 0) frame = 0;
			if (frame >= g_fatal.count) frame = g_fatal.count - 1;
			UploadFatalFrame(frame);

			float vw = W * 0.72f;
			float vh = vw * 9.0f / 16.0f;
			if (vh > H * 0.80f) {
				vh = H * 0.80f;
				vw = vh * 16.0f / 9.0f;
			}
			const float px0 = (W - vw) * 0.5f;
			const float py0 = (H - vh) * 0.44f;
			const float px1 = px0 + vw;
			const float py1 = py0 + vh;
			const float nx0 = px0 / W * 2.0f - 1.0f;
			const float nx1 = px1 / W * 2.0f - 1.0f;
			const float nyTop = 1.0f - py0 / H * 2.0f;
			const float nyBot = 1.0f - py1 / H * 2.0f;
			DrawQuad(ctx, nx0, nyTop, nx1, nyBot, g_pl.videoSRV, 1.0f, 1.0f, 1.0f, 1.0f);
		}

		ID3D11ShaderResourceView* nullSrv = nullptr;
		ctx->PSSetShaderResources(0, 1, &nullSrv);
		ctx->OMSetRenderTargets(0, nullptr, nullptr);
		bbRTV->Release();
	}

	// ---- Present hook ------------------------------------------------------
	HRESULT STDMETHODCALLTYPE PresentThunk(IDXGISwapChain* a_swap, UINT a_sync, UINT a_flags)
	{
		if (a_swap) {
			try {
				ID3D11Device* dev = nullptr;
				if (SUCCEEDED(a_swap->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) && dev) {
					if (!g_pl.ok || g_pl.device != dev) {
						const double now = NowSeconds();
						if (now - g_pl.lastInitAttempt >= 3.0) {
							g_pl.lastInitAttempt = now;
							if (InitPipeline(dev)) {
								spdlog::info("[VictoryEncore] kill replay capture pipeline ready");
							}
						}
					}
					dev->Release();
					if (g_pl.ok) {
						const double now = NowSeconds();
						const int mode = g_mode.load(std::memory_order_acquire);
						if (mode != g_seenMode) {
							g_seenMode = mode;
							g_pl.uploadedFrame = -1;
							g_fallbackTried = false;
						}
						if (mode == 0) {
							PollFatalClip(now);
							if (now - g_lastCapture >= kCaptureInterval) {
								g_lastCapture = now;
								CaptureFrame(a_swap, now);
							}
						} else {
							PollFatalClip(now);
							if (!g_fatal.ready) {
								if (HasUnfrozenRequest()) {
									// Tail of the fatal blow is still rendering: keep
									// recording until the window can be frozen.
									if (now - g_lastCapture >= kCaptureInterval) {
										g_lastCapture = now;
										CaptureFrame(a_swap, now);
									}
									PollFatalClip(NowSeconds());
								} else if (!g_fallbackTried) {
									g_fallbackTried = true;
									FreezeRingRange(now - kFallbackSeconds, now + 1.0,
										"fallback (no fatal blow marked)");
								}
							}
							DrawOverlay(a_swap);
						}
					}
				}
			} catch (...) {
			}
		}
		return g_originalPresent ? g_originalPresent(a_swap, a_sync, a_flags) : E_FAIL;
	}

	bool PatchSwapChainVtable(IDXGISwapChain* a_swap)
	{
		if (!a_swap) return false;
		void** vt = *reinterpret_cast<void***>(a_swap);
		if (!vt) return false;
		constexpr std::size_t kPresentSlot = 8;
		if (vt[kPresentSlot] == reinterpret_cast<void*>(&PresentThunk)) {
			g_hooked.store(true, std::memory_order_release);
			return true;
		}
		void* original = nullptr;
		if (!VE::Platform::PatchSlot(&vt[kPresentSlot], reinterpret_cast<void*>(&PresentThunk), original)) {
			return false;
		}
		if (!g_originalPresent) {
			g_originalPresent = reinterpret_cast<PresentFn>(original);
		}
		g_hooked.store(true, std::memory_order_release);
		return true;
	}

	void InstallHooks()
	{
		if (g_hooked.load(std::memory_order_acquire)) return;
		WNDCLASSEXW wc{};
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = ::DefWindowProcW;
		wc.hInstance = ::GetModuleHandleW(nullptr);
		wc.lpszClassName = L"VictoryEncoreReplayWindow";
		::RegisterClassExW(&wc);
		HWND hwnd = ::CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
			nullptr, nullptr, wc.hInstance, nullptr);
		if (!hwnd) return;

		ID3D11Device* dev = nullptr;
		ID3D11DeviceContext* ctx = nullptr;
		DXGI_SWAP_CHAIN_DESC sd{};
		sd.BufferCount = 1;
		sd.BufferDesc.Width = 64;
		sd.BufferDesc.Height = 64;
		sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		sd.OutputWindow = hwnd;
		sd.SampleDesc.Count = 1;
		sd.Windowed = TRUE;
		sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
		IDXGISwapChain* sc = nullptr;
		HRESULT hr = E_FAIL;
		const D3D_DRIVER_TYPE types[] = { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_NULL };
		D3D_FEATURE_LEVEL fl{};
		for (const auto type : types) {
			hr = ::D3D11CreateDeviceAndSwapChain(nullptr, type, nullptr, 0, nullptr, 0,
				D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
			if (SUCCEEDED(hr) && sc) break;
			sc = nullptr;
		}
		if (SUCCEEDED(hr) && sc) {
			PatchSwapChainVtable(sc);
			sc->Release();
		}
		if (ctx) ctx->Release();
		if (dev) dev->Release();
		sc = nullptr;

		// Also patch the IDXGISwapChain1 vtable (DXGI 1.2+), used by games that
		// create their swap chain through IDXGIFactory2::CreateSwapChainForHwnd.
		IDXGIFactory1* f1 = nullptr;
		if (SUCCEEDED(::CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f1))) && f1) {
			IDXGIFactory2* f2 = nullptr;
			if (SUCCEEDED(f1->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) && f2) {
				ID3D11Device* dev2 = nullptr;
				ID3D11DeviceContext* ctx2 = nullptr;
				if (SUCCEEDED(::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
						D3D11_SDK_VERSION, &dev2, &fl, &ctx2)) && dev2) {
					DXGI_SWAP_CHAIN_DESC1 sd1{};
					sd1.Width = 64;
					sd1.Height = 64;
					sd1.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
					sd1.SampleDesc.Count = 1;
					sd1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
					sd1.BufferCount = 2;
					sd1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
					IDXGISwapChain1* sc1 = nullptr;
					if (SUCCEEDED(f2->CreateSwapChainForHwnd(dev2, hwnd, &sd1, nullptr, nullptr, &sc1)) && sc1) {
						PatchSwapChainVtable(sc1);
						sc1->Release();
					}
				}
				if (ctx2) ctx2->Release();
				if (dev2) dev2->Release();
				f2->Release();
			}
			f1->Release();
		}
		::DestroyWindow(hwnd);
		::UnregisterClassW(wc.lpszClassName, wc.hInstance);
	}
}

namespace VE::ScreenReplay
{
	void Install()
	{
		static std::once_flag once;
		std::call_once(once, [] {
			InstallHooks();
			if (!g_hooked.load(std::memory_order_acquire)) {
				spdlog::warn("[VictoryEncore] kill replay: IDXGISwapChain::Present hook unavailable; "
				             "screen replay disabled");
			} else {
				spdlog::info("[VictoryEncore] kill replay: Present hook installed (frame ring {}x{}, {} frames)",
					kCapW, kCapH, kRingFrames);
			}
		});
	}

	double Now()
	{
		return NowSeconds();
	}

	bool Available()
	{
		return g_hooked.load(std::memory_order_acquire);
	}

	float ClipSeconds()
	{
		return g_clipSecondsPub.load(std::memory_order_acquire);
	}

	void MarkFatalBlow(double a_start, double a_end, const char* a_label)
	{
		if (!g_hooked.load(std::memory_order_acquire)) return;
		if (!std::isfinite(a_start) || !std::isfinite(a_end) || a_end <= a_start) return;
		std::scoped_lock lock(g_reqMutex);
		++g_reqGen;
		g_reqActive = true;
		g_reqTaken = false;
		g_reqStart = a_start;
		g_reqEnd = a_end;
		g_reqLabel = a_label ? a_label : "";
	}

	void ClampPendingClip()
	{
		if (!g_hooked.load(std::memory_order_acquire)) return;
		const double cap = NowSeconds();
		std::scoped_lock lock(g_reqMutex);
		if (g_reqActive && !g_reqTaken && g_reqEnd > cap) {
			g_reqEnd = cap;
		}
	}

	void ClearFatalBlow()
	{
		std::scoped_lock lock(g_reqMutex);
		++g_reqGen;
		g_reqActive = false;
		g_reqTaken = false;
		g_reqStart = 0.0;
		g_reqEnd = 0.0;
		g_reqLabel.clear();
	}

	void BeginIntroReplay(float a_introDuration)
	{
		if (!g_hooked.load(std::memory_order_acquire)) return;
		g_introDur.store((std::max)(0.1f, a_introDuration), std::memory_order_relaxed);
		if (g_mode.load(std::memory_order_acquire) != 1) {
			g_playT.store(0.0f, std::memory_order_relaxed);
			g_mode.store(1, std::memory_order_release);
		}
		spdlog::info("[VictoryEncore] intro screen replay armed: dark overlay + fatal clip for {}s intro",
			a_introDuration);
	}

	void SetIntroTime(float a_seconds)
	{
		g_playT.store(a_seconds, std::memory_order_relaxed);
	}

	void EndIntroReplay()
	{
		// The render thread notices the mode change on the next Present and
		// stops drawing the overlay (the frozen clip is kept until the next
		// fatal blow or ClearFatalBlow).
		g_mode.store(0, std::memory_order_release);
	}
}
