#include "stdafx.h"
#include "UIScaler.h"

#include <Spore\App\Canvas.h>
#include <Spore\App\cCheatManager.h>
#include <Spore\Graphics\RenderUtils.h>
#include <Spore\UTFWin\Constants.h>
#include <Spore\UTFWin\IWindowManager.h>
#include <Spore\UTFWin\WindowIterators.h>

#include <detours.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)

namespace UIScaler
{
	namespace
	{
		Config gConfig;
		char gIniPath[MAX_PATH] = {};
		char gLogPath[MAX_PATH] = {};
		FILE* gLogFile = nullptr;

		float gLastRealW = 0.0f;
		float gLastRealH = 0.0f;
		float gCurrentScale = 1.0f;
		float gVirtualW = 0.0f;
		float gVirtualH = 0.0f;
		float gSavedToggleScale = 1.60f;
		bool gInternalResize = false;
		// Maps IWindow* -> original unscaled area (cleaned up in Window::Dispose detour)
		std::unordered_map<uintptr_t, Math::Rectangle> gOrigAreas;

		DWORD gLastUpdateCheck = 0;
		DWORD gLastChildScan = 0;
		bool gPrevPlus = false;
		bool gPrevMinus = false;
		bool gPrevZero = false;
		bool gPrevBlend = false;
		bool gPrevDump = false;
		bool gPrevProbe = false;
		bool gPrevVP = false;
		bool gProbeNextRender = false;
		int gProbeFrameCallsLeft = 0;
		int gProbeCallIndex = 0;
		bool gScaleSubViewports = true;
		bool gInInternalVP = false;
		bool gInInternalRT = false;
		IDirect3DSurface9* gCurrentOrigRT = nullptr;
		IDirect3DSurface9* gCurrentOrigDS = nullptr;
		int gRTRedirectLogCount = 0;
		int gNonBBRTLogCount = 0;

		// WindowManager & D3D9 vtable hooks
		using WMRenderFn = void(__thiscall*)(UTFWin::IWindowManager*, const Math::Rectangle&);
		using WMGetWinAtPosFn = UTFWin::IWindow*(__thiscall*)(UTFWin::IWindowManager*, const Math::Point&);
		using D3DResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
		using D3DPresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
		using D3DSetViewportFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const D3DVIEWPORT9*);
		using D3DClearFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
		using D3DColorFillFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, D3DCOLOR);
		using D3DStretchRectFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE);
		using D3DSetRTFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
		using D3DSetDSFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*);
		using D3DDrawPrimFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
		using D3DDrawIdxPrimFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
		using D3DDrawPrimUPFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
		using D3DDrawIdxPrimUPFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);

		bool gWMHooked = false;
		bool gResetHooked = false;
		WMRenderFn gOrigWMRender = nullptr;
		WMGetWinAtPosFn gOrigWMGetWinAtPos = nullptr;
		D3DResetFn gOrigD3DReset = nullptr;
		D3DPresentFn gOrigD3DPresent = nullptr;
		D3DSetViewportFn gOrigD3DSetViewport = nullptr;
		D3DClearFn gOrigD3DClear = nullptr;
		D3DColorFillFn gOrigD3DColorFill = nullptr;
		D3DStretchRectFn gOrigD3DStretchRect = nullptr;
		D3DSetRTFn gOrigD3DSetRT = nullptr;
		D3DSetDSFn gOrigD3DSetDS = nullptr;
		D3DDrawPrimFn gOrigD3DDrawPrim = nullptr;
		D3DDrawIdxPrimFn gOrigD3DDrawIdxPrim = nullptr;
		D3DDrawPrimUPFn gOrigD3DDrawPrimUP = nullptr;
		D3DDrawIdxPrimUPFn gOrigD3DDrawIdxPrimUP = nullptr;
		bool gProbePresentNext = false;
		bool gInProbeOrig = false;
		int gProbeTraceCount = 0;
		int gPickBurstLeft = 0;
		DWORD gPickBurstUntil = 0;
		uintptr_t gDisasmSeen[12] = {};
		int gDisasmSeenCount = 0;
		IDirect3DPixelShader9* gMinimapPS = nullptr;
		IDirect3DPixelShader9* gCheckedNonMinimapPS[16] = {};
		int gCheckedNonMinimapPSCount = 0;
		bool gLoggedMinimapFix = false;
		bool IsShaderAlreadySeen(void* obj)
		{
			if (!obj) return true;
			uintptr_t key = reinterpret_cast<uintptr_t>(obj);
			for (int i = 0; i < gDisasmSeenCount; ++i)
				if (gDisasmSeen[i] == key) return true;
			return false;
		}
		int gVPLogCount = 0;
		int gVPUILogCount = 0;
		int gFrameRenderCount = 0;
		int gLastFrameRenderCount = 0;

		int gRenderLogCount = 0;
		int gHitLogCount = 0;
		bool gLoggedVtable = false;
		bool gLoggedRTMismatch = false;

		// D3D9 Virtual UI RenderTarget resources
		IDirect3DTexture9* gUITexture = nullptr;
		IDirect3DSurface9* gUISurface = nullptr;
		IDirect3DSurface9* gUIDepth = nullptr;
		IDirect3DSurface9* gProbeSysMem = nullptr;
		IDirect3DSurface9* gProbeRTSysMem = nullptr;
		IDirect3DStateBlock9* gStateBlock = nullptr;
		IDirect3DVertexShader9* gQuadVS = nullptr;
		IDirect3DPixelShader9* gQuadPS = nullptr;
		IDirect3DVertexDeclaration9* gQuadDecl = nullptr;
		IDirect3DVertexBuffer9* gQuadVB = nullptr;
		UINT gVBWidth = 0;
		UINT gVBHeight = 0;
		bool gTriedShaders = false;
		bool gShadersReady = false;
		UINT gRTWidth = 0;
		UINT gRTHeight = 0;
		bool gInUIRender = false;

		struct QuadVertex
		{
			float x, y, z, rhw;
			float u, v;
		};
		static constexpr DWORD kQuadFVF = D3DFVF_XYZRHW | D3DFVF_TEX1;

		struct ShaderQuadVertex
		{
			float x, y, z, w;
			float u, v;
		};

		// Minimal ID3DBlob interface (no d3dcompiler.h / .lib dependency needed)
		struct SimpleBlob : public IUnknown
		{
			virtual LPVOID STDMETHODCALLTYPE GetBufferPointer() = 0;
			virtual SIZE_T STDMETHODCALLTYPE GetBufferSize() = 0;
		};
		using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR, UINT, UINT, SimpleBlob**, SimpleBlob**);
		using D3DDisassembleFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, UINT, LPCSTR, SimpleBlob**);
		D3DDisassembleFn gD3DDisassemble = nullptr;
		bool gTriedDisasm = false;

		void DisassembleShaderOnce(const char* kind, void* shaderObj, bool isPS)
		{
			if (!shaderObj) return;
			uintptr_t key = reinterpret_cast<uintptr_t>(shaderObj);
			for (int i = 0; i < gDisasmSeenCount; ++i)
			{
				if (gDisasmSeen[i] == key) return;
			}
			if (gDisasmSeenCount >= 12) return;
			gDisasmSeen[gDisasmSeenCount++] = key;

			if (!gTriedDisasm)
			{
				gTriedDisasm = true;
				HMODULE hComp = GetModuleHandleA("d3dcompiler_47.dll");
				if (!hComp) hComp = LoadLibraryA("d3dcompiler_47.dll");
				if (!hComp) hComp = LoadLibraryA("d3dcompiler_43.dll");
				if (hComp) gD3DDisassemble = reinterpret_cast<D3DDisassembleFn>(GetProcAddress(hComp, "D3DDisassemble"));
			}
			if (!gD3DDisassemble)
			{
				Log("    DISASM %s %p: D3DDisassemble unavailable", kind, shaderObj);
				return;
			}

			UINT size = 0;
			HRESULT hr = isPS
				? static_cast<IDirect3DPixelShader9*>(shaderObj)->GetFunction(nullptr, &size)
				: static_cast<IDirect3DVertexShader9*>(shaderObj)->GetFunction(nullptr, &size);
			if (FAILED(hr) || size == 0 || size > 65536)
			{
				Log("    DISASM %s %p: GetFunction size failed hr=0x%08X size=%u", kind, shaderObj, static_cast<unsigned int>(hr), size);
				return;
			}
			std::vector<uint8_t> buf(size);
			hr = isPS
				? static_cast<IDirect3DPixelShader9*>(shaderObj)->GetFunction(buf.data(), &size)
				: static_cast<IDirect3DVertexShader9*>(shaderObj)->GetFunction(buf.data(), &size);
			if (FAILED(hr)) return;

			SimpleBlob* out = nullptr;
			hr = gD3DDisassemble(buf.data(), size, 0, nullptr, &out);
			if (SUCCEEDED(hr) && out)
			{
				const char* text = static_cast<const char*>(out->GetBufferPointer());
				size_t len = out->GetBufferSize();
				Log("    DISASM %s %p (%u bytes):", kind, shaderObj, size);
				size_t pos = 0;
				int lines = 0;
				while (pos < len && lines < 120)
				{
					size_t end = pos;
					while (end < len && text[end] != '\n' && text[end] != '\r' && text[end] != '\0') ++end;
					if (end > pos)
					{
						char lineBuf[256] = {};
						size_t cp = (end - pos < sizeof(lineBuf) - 1) ? (end - pos) : (sizeof(lineBuf) - 1);
						memcpy(lineBuf, text + pos, cp);
						Log("      | %s", lineBuf);
						++lines;
					}
					pos = end + 1;
					if (text[end] == '\0') break;
				}
				out->Release();
			}
		}

		bool EnsureBlitShaders(IDirect3DDevice9* dev)
		{
			if (gShadersReady) return true;
			if (gTriedShaders || !dev) return false;
			gTriedShaders = true;

			HMODULE hComp = LoadLibraryA("d3dcompiler_47.dll");
			if (!hComp) hComp = LoadLibraryA("d3dcompiler_43.dll");
			if (!hComp)
			{
				Log("WARNING: d3dcompiler DLL not found; falling back to fixed-function blit.");
				return false;
			}
			auto pCompile = reinterpret_cast<D3DCompileFn>(GetProcAddress(hComp, "D3DCompile"));
			if (!pCompile)
			{
				Log("WARNING: D3DCompile export not found; falling back to fixed-function blit.");
				return false;
			}

			static const char* kVS =
				"struct VSIn  { float4 pos : POSITION; float2 uv : TEXCOORD0; };\n"
				"struct VSOut { float4 pos : POSITION; float2 uv : TEXCOORD0; };\n"
				"VSOut main(VSIn i) { VSOut o; o.pos = i.pos; o.uv = i.uv; return o; }\n";
			static const char* kPS =
				"sampler2D tex0 : register(s0);\n"
				"float4 main(float2 uv : TEXCOORD0) : COLOR { return tex2D(tex0, uv); }\n";

			SimpleBlob* vsBlob = nullptr;
			SimpleBlob* psBlob = nullptr;
			SimpleBlob* errBlob = nullptr;
			HRESULT hrVS = pCompile(kVS, strlen(kVS), nullptr, nullptr, nullptr, "main", "vs_2_0", 0, 0, &vsBlob, &errBlob);
			if (errBlob) { errBlob->Release(); errBlob = nullptr; }
			HRESULT hrPS = pCompile(kPS, strlen(kPS), nullptr, nullptr, nullptr, "main", "ps_2_0", 0, 0, &psBlob, &errBlob);
			if (errBlob) { errBlob->Release(); errBlob = nullptr; }

			if (FAILED(hrVS) || !vsBlob || FAILED(hrPS) || !psBlob)
			{
				Log("WARNING: Blit shader compile failed hrVS=0x%08X hrPS=0x%08X.",
					static_cast<unsigned int>(hrVS), static_cast<unsigned int>(hrPS));
				if (vsBlob) vsBlob->Release();
				if (psBlob) psBlob->Release();
				return false;
			}

			hrVS = dev->CreateVertexShader(reinterpret_cast<const DWORD*>(vsBlob->GetBufferPointer()), &gQuadVS);
			hrPS = dev->CreatePixelShader(reinterpret_cast<const DWORD*>(psBlob->GetBufferPointer()), &gQuadPS);
			vsBlob->Release();
			psBlob->Release();

			static const D3DVERTEXELEMENT9 kDecl[] = {
				{ 0, 0,  D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
				{ 0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
				D3DDECL_END()
			};
			HRESULT hrDecl = dev->CreateVertexDeclaration(kDecl, &gQuadDecl);

			if (FAILED(hrVS) || !gQuadVS || FAILED(hrPS) || !gQuadPS || FAILED(hrDecl) || !gQuadDecl)
			{
				Log("WARNING: CreateVertexShader/PixelShader/Decl failed (0x%08X / 0x%08X / 0x%08X).",
					static_cast<unsigned int>(hrVS), static_cast<unsigned int>(hrPS), static_cast<unsigned int>(hrDecl));
				if (gQuadVS) { gQuadVS->Release(); gQuadVS = nullptr; }
				if (gQuadPS) { gQuadPS->Release(); gQuadPS = nullptr; }
				if (gQuadDecl) { gQuadDecl->Release(); gQuadDecl = nullptr; }
				return false;
			}

			gShadersReady = true;
			Log("Compiled HLSL vs_2_0/ps_2_0 blit shaders + VertexDeclaration.");
			return true;
		}

		bool EnsureQuadVB(IDirect3DDevice9* dev, UINT w, UINT h)
		{
			if (!dev || w < 64 || h < 64) return false;
			if (gQuadVB && gVBWidth == w && gVBHeight == h) return true;

			if (gQuadVB) { gQuadVB->Release(); gQuadVB = nullptr; gVBWidth = gVBHeight = 0; }

			if (FAILED(dev->CreateVertexBuffer(sizeof(ShaderQuadVertex) * 4, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &gQuadVB, nullptr)) || !gQuadVB)
				return false;

			// D3D9 NDC half-pixel offset: shift by (-1/w, +1/h) so texels map 1:1 to pixels
			float ox = -1.0f / static_cast<float>(w);
			float oy = 1.0f / static_cast<float>(h);
			ShaderQuadVertex verts[4] = {
				{ -1.0f + ox,  1.0f + oy, 0.0f, 1.0f, 0.0f, 0.0f },
				{  1.0f + ox,  1.0f + oy, 0.0f, 1.0f, 1.0f, 0.0f },
				{ -1.0f + ox, -1.0f + oy, 0.0f, 1.0f, 0.0f, 1.0f },
				{  1.0f + ox, -1.0f + oy, 0.0f, 1.0f, 1.0f, 1.0f },
			};
			void* ptr = nullptr;
			if (SUCCEEDED(gQuadVB->Lock(0, sizeof(verts), &ptr, 0)) && ptr)
			{
				memcpy(ptr, verts, sizeof(verts));
				gQuadVB->Unlock();
			}
			gVBWidth = w;
			gVBHeight = h;
			return true;
		}

		void ProbeSurface(IDirect3DDevice9* dev, const char* label, IDirect3DSurface9* surf, IDirect3DSurface9*& sysMem, UINT w, UINT h, D3DFORMAT fmt)
		{
			if (!dev || !surf || w < 10 || h < 10) return;
			if (fmt != D3DFMT_A8R8G8B8 && fmt != D3DFMT_X8R8G8B8)
			{
				Log("PROBE %s: unsupported format=%u (%ux%u)", label, static_cast<unsigned int>(fmt), w, h);
				return;
			}
			if (!sysMem)
			{
				dev->CreateOffscreenPlainSurface(w, h, fmt, D3DPOOL_SYSTEMMEM, &sysMem, nullptr);
			}
			if (sysMem)
			{
				HRESULT hr = dev->GetRenderTargetData(surf, sysMem);
				if (SUCCEEDED(hr))
				{
					D3DLOCKED_RECT lr = {};
					if (SUCCEEDED(sysMem->LockRect(&lr, nullptr, D3DLOCK_READONLY)))
					{
						auto sample = [&](UINT px, UINT py) -> DWORD {
							return *reinterpret_cast<DWORD*>(static_cast<uint8_t*>(lr.pBits) + py * lr.Pitch + px * 4);
						};
						Log("PROBE %s(%ux%u fmt=%u): tl=0x%08X tr=0x%08X center=0x%08X bl=0x%08X br=0x%08X",
							label, w, h, static_cast<unsigned int>(fmt),
							sample(0, 0), sample(w - 1, 0), sample(w / 2, h / 2), sample(0, h - 1), sample(w - 1, h - 1));
						sysMem->UnlockRect();
					}
				}
				else
				{
					Log("PROBE %s: GetRenderTargetData failed hr=0x%08X", label, static_cast<unsigned int>(hr));
				}
			}
		}

		float ClampFloat(float v, float lo, float hi)
		{
			if (v < lo) return lo;
			if (v > hi) return hi;
			return v;
		}

		bool MatchesSize(const Math::Rectangle& a, float w, float h)
		{
			if (w < 100.0f || h < 100.0f) return false;
			float aw = a.x2 - a.x1;
			float ah = a.y2 - a.y1;
			return std::fabs(a.x1) <= 2.0f && std::fabs(a.y1) <= 2.0f &&
				std::fabs(aw - w) <= 6.0f && std::fabs(ah - h) <= 6.0f;
		}

		bool IsCurrentRTBackBuffer(IDirect3DDevice9* dev, UINT* outW = nullptr, UINT* outH = nullptr, D3DFORMAT* outFmt = nullptr)
		{
			if (!dev) return false;
			IDirect3DSurface9* curRT = nullptr;
			if (FAILED(dev->GetRenderTarget(0, &curRT)) || !curRT) return false;

			IDirect3DSurface9* bb = nullptr;
			bool isBB = false;
			if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb)
			{
				isBB = (curRT == bb);
				if (isBB && (outW || outH || outFmt))
				{
					D3DSURFACE_DESC d = {};
					if (SUCCEEDED(bb->GetDesc(&d)))
					{
						if (outW) *outW = d.Width;
						if (outH) *outH = d.Height;
						if (outFmt) *outFmt = d.Format;
					}
				}
				bb->Release();
			}
			curRT->Release();
			return isBB;
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
		{
			Log("IDirect3DDevice9::Reset called -> releasing UI RenderTarget.");
			ReleaseRenderTargets();
			HRESULT hr = gOrigD3DReset(dev, pp);
			if (SUCCEEDED(hr) && pp && pp->BackBufferWidth >= 640 && pp->BackBufferHeight >= 480)
			{
				Log("Reset succeeded: %ux%u", pp->BackBufferWidth, pp->BackBufferHeight);
				gLastRealW = static_cast<float>(pp->BackBufferWidth);
				gLastRealH = static_cast<float>(pp->BackBufferHeight);
			}
			return hr;
		}

		struct SeenVP
		{
			DWORD x, y, w, h;
			bool inUI;
			bool isBB;
		};
		SeenVP gSeenVPs[32] = {};
		int gSeenVPCount = 0;
		bool gVPShouldLog(DWORD x, DWORD y, DWORD w, DWORD h, bool inUI, bool isBB)
		{
			for (int i = 0; i < gSeenVPCount; ++i)
			{
				const auto& s = gSeenVPs[i];
				if (s.inUI == inUI && s.isBB == isBB &&
					(s.x > x ? s.x - x : x - s.x) <= 4 &&
					(s.y > y ? s.y - y : y - s.y) <= 4 &&
					(s.w > w ? s.w - w : w - s.w) <= 4 &&
					(s.h > h ? s.h - h : h - s.h) <= 4)
					return false;
			}
			if (gSeenVPCount < 32)
			{
				gSeenVPs[gSeenVPCount++] = { x, y, w, h, inUI, isBB };
				return true;
			}
			return false;
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DSetViewport(IDirect3DDevice9* dev, const D3DVIEWPORT9* pVP)
		{
			if (pVP && !gInInternalVP && IsScalingActive())
			{
				float rW = gLastRealW;
				float rH = gLastRealH;
				bool isSubRect = (rW >= 640.0f && rH >= 480.0f &&
					pVP->Width >= 16 && pVP->Height >= 16 &&
					(pVP->Width < static_cast<DWORD>(rW - 8.0f) || pVP->Height < static_cast<DWORD>(rH - 8.0f)));
				// Skip power-of-two shadow/effect passes anchored at (0,0) (e.g. 512x512 seen in v15 log)
				bool isOriginEffectPass = (pVP->X == 0 && pVP->Y == 0 && pVP->Width == pVP->Height && pVP->Width >= 256);

				if (gInUIRender && gUISurface && rW >= 640.0f && rH >= 480.0f &&
					pVP->X == 0 && pVP->Y == 0 &&
					pVP->Width >= static_cast<DWORD>(rW - 8.0f) &&
					pVP->Height >= static_cast<DWORD>(rH - 8.0f))
				{
					IDirect3DSurface9* curRT = nullptr;
					bool isUI = false;
					if (SUCCEEDED(dev->GetRenderTarget(0, &curRT)) && curRT)
					{
						isUI = (curRT == gUISurface);
						curRT->Release();
					}
					if (isUI)
					{
						D3DVIEWPORT9 uiVP = {
							0, 0,
							static_cast<DWORD>(gVirtualW + 0.5f),
							static_cast<DWORD>(gVirtualH + 0.5f),
							pVP->MinZ, pVP->MaxZ
						};
						if (gVPShouldLog(pVP->X, pVP->Y, pVP->Width, pVP->Height, true, false))
						{
							Log("SetViewport(inUI) clamped fullscreen: (%u,%u %ux%u) -> (0,0 %ux%u)",
								pVP->X, pVP->Y, pVP->Width, pVP->Height, uiVP.Width, uiVP.Height);
						}
						return gOrigD3DSetViewport(dev, &uiVP);
					}
				}

				if (isSubRect && !isOriginEffectPass)
				{
					if (gInUIRender)
					{
						if (gVPShouldLog(pVP->X, pVP->Y, pVP->Width, pVP->Height, true, false))
						{
							Log("SetViewport(inUI): (%u,%u %ux%u) z=[%.2f..%.2f]",
								pVP->X, pVP->Y, pVP->Width, pVP->Height, pVP->MinZ, pVP->MaxZ);
						}
					}
					else if (IsCurrentRTBackBuffer(dev))
					{
						float s = gCurrentScale;
						DWORD maxW = static_cast<DWORD>(rW + 0.5f);
						DWORD maxH = static_cast<DWORD>(rH + 0.5f);
						D3DVIEWPORT9 sv = *pVP;
						sv.X = static_cast<DWORD>(pVP->X * s + 0.5f);
						sv.Y = static_cast<DWORD>(pVP->Y * s + 0.5f);
						sv.Width = static_cast<DWORD>(pVP->Width * s + 0.5f);
						sv.Height = static_cast<DWORD>(pVP->Height * s + 0.5f);
						if (sv.X < maxW && sv.Y < maxH)
						{
							if (sv.X + sv.Width > maxW) sv.Width = maxW - sv.X;
							if (sv.Y + sv.Height > maxH) sv.Height = maxH - sv.Y;
							if (gVPShouldLog(pVP->X, pVP->Y, pVP->Width, pVP->Height, false, true))
							{
								Log("SetViewport(BB) scaleVP=%d %.2fx: (%u,%u %ux%u) -> (%u,%u %ux%u)",
									gScaleSubViewports ? 1 : 0, s, pVP->X, pVP->Y, pVP->Width, pVP->Height,
									sv.X, sv.Y, sv.Width, sv.Height);
							}
							if (gScaleSubViewports)
								return gOrigD3DSetViewport(dev, &sv);
						}
					}
				}
			}
			return gOrigD3DSetViewport(dev, pVP);
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DPresent(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND hWnd, const RGNDATA* dirty)
		{
			gLastFrameRenderCount = gFrameRenderCount;
			gFrameRenderCount = 0;
			if (gProbePresentNext && dev)
			{
				gProbePresentNext = false;
				gProbeFrameCallsLeft = 0;
				IDirect3DSurface9* bb = nullptr;
				if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb)
				{
					D3DSURFACE_DESC d = {};
					if (SUCCEEDED(bb->GetDesc(&d)))
					{
						ProbeSurface(dev, "atPresent", bb, gProbeRTSysMem, d.Width, d.Height, d.Format);
						Log("PROBE END: uiRendersThisFrame=%d scaleVP=%d", gLastFrameRenderCount, gScaleSubViewports ? 1 : 0);
					}
					bb->Release();
				}
			}
			return gOrigD3DPresent(dev, src, dst, hWnd, dirty);
		}

		void __fastcall Hooked_WMRender(UTFWin::IWindowManager* wm, void* /*edx*/, const Math::Rectangle& area)
		{
			uintptr_t exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
			uintptr_t retRVA = reinterpret_cast<uintptr_t>(_ReturnAddress()) - exeBase;
			OnWindowManagerRender(wm, area, gOrigWMRender, retRVA);
		}

		UTFWin::IWindow* __fastcall Hooked_WMGetWinAtPos(UTFWin::IWindowManager* wm, void* /*edx*/, const Math::Point& pt)
		{
			return OnGetWindowAtPosition(wm, pt, gOrigWMGetWinAtPos);
		}

		void LogDrawState(IDirect3DDevice9* dev, const char* kind, UINT primCount, bool afterDraw, INT baseV = 0, UINT minV = 0, UINT numV = 0, UINT startI = 0)
		{
			if (!gInProbeOrig || gProbeTraceCount >= 300) return;
			if (afterDraw)
			{
				// Only x-ray gUISurface after each draw on CALL #2+ (where 0xFF595959 / 0xFFFFFFFF appears!)
				if (gProbeCallIndex >= 2 && gUISurface && gRTWidth > 0 && gRTHeight > 0)
				{
					char label[32];
					snprintf(label, sizeof(label), "c%d_after#%d", gProbeCallIndex, gProbeTraceCount);
					ProbeSurface(dev, label, gUISurface, gProbeSysMem, gRTWidth, gRTHeight, D3DFMT_A8R8G8B8);
				}
				return;
			}
			++gProbeTraceCount;
			IDirect3DBaseTexture9* t0 = nullptr;
			IDirect3DBaseTexture9* t1 = nullptr;
			IDirect3DPixelShader9* ps = nullptr;
			IDirect3DVertexShader9* vs = nullptr;
			DWORD fvf = 0, ab = 0, sb = 0, db = 0, tf = 0, st = 0;
			RECT sc = {};
			D3DVIEWPORT9 vp = {};
			dev->GetTexture(0, &t0);
			dev->GetTexture(1, &t1);
			dev->GetPixelShader(&ps);
			dev->GetVertexShader(&vs);
			dev->GetFVF(&fvf);
			dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &ab);
			dev->GetRenderState(D3DRS_SRCBLEND, &sb);
			dev->GetRenderState(D3DRS_DESTBLEND, &db);
			dev->GetRenderState(D3DRS_TEXTUREFACTOR, &tf);
			dev->GetRenderState(D3DRS_SCISSORTESTENABLE, &st);
			dev->GetScissorRect(&sc);
			dev->GetViewport(&vp);
			Log("  TRACE c%d#%d %s prims=%u (bv=%d mv=%u nv=%u si=%u) tex0=%p tex1=%p vs=%p ps=%p fvf=0x%X blend=%u(%u,%u) scissor=%u(%ld,%ld-%ld,%ld) vp=(%u,%u %ux%u)",
				gProbeCallIndex, gProbeTraceCount, kind, primCount, baseV, minV, numV, startI,
				t0, t1, vs, ps, fvf, ab, sb, db,
				st, sc.left, sc.top, sc.right, sc.bottom, vp.X, vp.Y, vp.Width, vp.Height);
			bool wantDetail = (gProbeCallIndex >= 2) ||
				(gProbeCallIndex == 1 && (IsShaderAlreadySeen(vs) == false || IsShaderAlreadySeen(ps) == false || primCount <= 12));
			if (wantDetail)
			{
				DWORD ze = 0, zw = 0, zf = 0, ste = 0, stf = 0, str = 0, ate = 0, atf = 0, atr = 0;
				DWORD cwe = 0, cull = 0, bop = 0, sab = 0, sba = 0, dba = 0, srgbw = 0, clip = 0, fill = 0, fog = 0;
				dev->GetRenderState(D3DRS_ZENABLE, &ze);
				dev->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
				dev->GetRenderState(D3DRS_ZFUNC, &zf);
				dev->GetRenderState(D3DRS_STENCILENABLE, &ste);
				dev->GetRenderState(D3DRS_STENCILFUNC, &stf);
				dev->GetRenderState(D3DRS_STENCILREF, &str);
				dev->GetRenderState(D3DRS_ALPHATESTENABLE, &ate);
				dev->GetRenderState(D3DRS_ALPHAFUNC, &atf);
				dev->GetRenderState(D3DRS_ALPHAREF, &atr);
				dev->GetRenderState(D3DRS_COLORWRITEENABLE, &cwe);
				dev->GetRenderState(D3DRS_CULLMODE, &cull);
				dev->GetRenderState(D3DRS_BLENDOP, &bop);
				dev->GetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, &sab);
				dev->GetRenderState(D3DRS_SRCBLENDALPHA, &sba);
				dev->GetRenderState(D3DRS_DESTBLENDALPHA, &dba);
				dev->GetRenderState(D3DRS_SRGBWRITEENABLE, &srgbw);
				dev->GetRenderState(D3DRS_CLIPPLANEENABLE, &clip);
				dev->GetRenderState(D3DRS_FILLMODE, &fill);
				dev->GetRenderState(D3DRS_FOGENABLE, &fog);
				Log("    RS: z=%u/%u/%u st=%u/%u/%u at=%u/%u/%u cwe=0x%X cull=%u bop=%u sep=%u(%u,%u) srgbW=%u clip=0x%X fill=%u fog=%u tf=0x%08X",
					ze, zw, zf, ste, stf, str, ate, atf, atr, cwe, cull, bop, sab, sba, dba, srgbw, clip, fill, fog, tf);

				IDirect3DVertexDeclaration9* decl = nullptr;
				dev->GetVertexDeclaration(&decl);
				IDirect3DVertexBuffer9* vb = nullptr;
				UINT vbOff = 0, vbStride = 0;
				dev->GetStreamSource(0, &vb, &vbOff, &vbStride);
				IDirect3DIndexBuffer9* ib = nullptr;
				dev->GetIndices(&ib);
				Log("    IA: decl=%p vb=%p off=%u stride=%u ib=%p", decl, vb, vbOff, vbStride, ib);
				if (decl)
				{
					D3DVERTEXELEMENT9 elems[16] = {};
					UINT numElems = 16;
					if (SUCCEEDED(decl->GetDeclaration(elems, &numElems)))
					{
						for (UINT i = 0; i < numElems && elems[i].Stream != 0xFF; ++i)
						{
							Log("      el[%u]: st=%u off=%u type=%u usage=%u/%u",
								i, elems[i].Stream, elems[i].Offset, elems[i].Type, elems[i].Usage, elems[i].UsageIndex);
						}
					}
					decl->Release();
				}
				if (vb)
				{
					D3DVERTEXBUFFER_DESC vbd = {};
					if (SUCCEEDED(vb->GetDesc(&vbd)))
					{
						Log("      vbDesc: sz=%u usage=0x%X fmt=%u pool=%u fvf=0x%X", vbd.Size, vbd.Usage, vbd.Format, vbd.Pool, vbd.FVF);
					}
					vb->Release();
				}
				if (ib) ib->Release();

				float vsc[32] = {};
				float psc[16] = {};
				if (vs && SUCCEEDED(dev->GetVertexShaderConstantF(0, vsc, 8)))
				{
					Log("    vsc0=(%.4f,%.4f,%.4f,%.4f) vsc1=(%.4f,%.4f,%.4f,%.4f) vsc2=(%.4f,%.4f,%.4f,%.4f) vsc3=(%.4f,%.4f,%.4f,%.4f)",
						vsc[0], vsc[1], vsc[2], vsc[3], vsc[4], vsc[5], vsc[6], vsc[7],
						vsc[8], vsc[9], vsc[10], vsc[11], vsc[12], vsc[13], vsc[14], vsc[15]);
					Log("    vsc4=(%.4f,%.4f,%.4f,%.4f) vsc5=(%.4f,%.4f,%.4f,%.4f) vsc6=(%.4f,%.4f,%.4f,%.4f) vsc7=(%.4f,%.4f,%.4f,%.4f)",
						vsc[16], vsc[17], vsc[18], vsc[19], vsc[20], vsc[21], vsc[22], vsc[23],
						vsc[24], vsc[25], vsc[26], vsc[27], vsc[28], vsc[29], vsc[30], vsc[31]);
					float vsc96[16] = {};
					if (SUCCEEDED(dev->GetVertexShaderConstantF(96, vsc96, 4)))
					{
						Log("    vsc96=(%.5f,%.5f,%.5f,%.5f) vsc97=(%.5f,%.5f,%.5f,%.5f) vsc98=(%.5f,%.5f,%.5f,%.5f) vsc99=(%.5f,%.5f,%.5f,%.5f)",
							vsc96[0], vsc96[1], vsc96[2], vsc96[3], vsc96[4], vsc96[5], vsc96[6], vsc96[7],
							vsc96[8], vsc96[9], vsc96[10], vsc96[11], vsc96[12], vsc96[13], vsc96[14], vsc96[15]);
					}
				}
				if (ps && SUCCEEDED(dev->GetPixelShaderConstantF(0, psc, 4)))
				{
					Log("    psc0=(%.4f,%.4f,%.4f,%.4f) psc1=(%.4f,%.4f,%.4f,%.4f) psc2=(%.4f,%.4f,%.4f,%.4f) psc3=(%.4f,%.4f,%.4f,%.4f)",
						psc[0], psc[1], psc[2], psc[3], psc[4], psc[5], psc[6], psc[7],
						psc[8], psc[9], psc[10], psc[11], psc[12], psc[13], psc[14], psc[15]);
				}
				DWORD srgb0 = 0, addU = 0, addV = 0, minF = 0, magF = 0;
				dev->GetSamplerState(0, D3DSAMP_SRGBTEXTURE, &srgb0);
				dev->GetSamplerState(0, D3DSAMP_ADDRESSU, &addU);
				dev->GetSamplerState(0, D3DSAMP_ADDRESSV, &addV);
				dev->GetSamplerState(0, D3DSAMP_MINFILTER, &minF);
				dev->GetSamplerState(0, D3DSAMP_MAGFILTER, &magF);
				Log("    SAMP0: srgb=%u addr=%u/%u filter=%u/%u", srgb0, addU, addV, minF, magF);
				if (t0)
				{
					D3DRESOURCETYPE rt = t0->GetType();
					if (rt == D3DRTYPE_TEXTURE)
					{
						D3DSURFACE_DESC td = {};
						if (SUCCEEDED(static_cast<IDirect3DTexture9*>(t0)->GetLevelDesc(0, &td)))
							Log("    TEX0: %ux%u fmt=%u pool=%u usage=0x%X", td.Width, td.Height, td.Format, td.Pool, td.Usage);
					}
				}
				if (t1 && t1 != t0 && t1->GetType() == D3DRTYPE_TEXTURE)
				{
					D3DSURFACE_DESC td = {};
					if (SUCCEEDED(static_cast<IDirect3DTexture9*>(t1)->GetLevelDesc(0, &td)))
						Log("    TEX1: %ux%u fmt=%u pool=%u usage=0x%X", td.Width, td.Height, td.Format, td.Pool, td.Usage);
				}
				DisassembleShaderOnce("VS", vs, false);
				DisassembleShaderOnce("PS", ps, true);
			}
			if (t0) t0->Release();
			if (t1) t1->Release();
			if (ps) ps->Release();
			if (vs) vs->Release();
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DClear(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil)
		{
			if (gInProbeOrig && gProbeTraceCount < 24)
			{
				++gProbeTraceCount;
				Log("  TRACE Clear count=%u flags=0x%X color=0x%08X z=%.2f", count, flags, static_cast<unsigned int>(color), z);
			}
			return gOrigD3DClear(dev, count, rects, flags, color, z, stencil);
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DColorFill(IDirect3DDevice9* dev, IDirect3DSurface9* surf, const RECT* rect, D3DCOLOR color)
		{
			if (gInProbeOrig && gProbeTraceCount < 24)
			{
				++gProbeTraceCount;
				Log("  TRACE ColorFill surf=%p color=0x%08X", surf, static_cast<unsigned int>(color));
			}
			return gOrigD3DColorFill(dev, surf, rect, color);
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DStretchRect(IDirect3DDevice9* dev, IDirect3DSurface9* src, const RECT* srcR, IDirect3DSurface9* dst, const RECT* dstR, D3DTEXTUREFILTERTYPE flt)
		{
			if (gInProbeOrig && gProbeTraceCount < 24)
			{
				++gProbeTraceCount;
				Log("  TRACE StretchRect src=%p dst=%p", src, dst);
			}
			return gOrigD3DStretchRect(dev, src, srcR, dst, dstR, flt);
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DSetRT(IDirect3DDevice9* dev, DWORD idx, IDirect3DSurface9* surf)
		{
			if (gInProbeOrig && gProbeTraceCount < 24)
			{
				++gProbeTraceCount;
				Log("  TRACE SetRT[%u]=%p", idx, surf);
			}
			// If Spore temporarily switches to an offscreen RT (e.g. Space Stage comm portrait)
			// inside WM::func11 and then tries to restore the physical backbuffer (gCurrentOrigRT),
			// redirect it back to gUISurface so the rest of the dialog renders into the virtual UI RT
			// instead of unscaled 1:1 onto the backbuffer clipped at virtualW!
			if (gInUIRender && !gInInternalRT && idx == 0 && surf && gUISurface && surf == gCurrentOrigRT)
			{
				if (gRTRedirectLogCount < 10)
				{
					++gRTRedirectLogCount;
					Log("SetRT(inUI) redirected backbuffer %p -> gUISurface %p", surf, gUISurface);
				}
				return gOrigD3DSetRT(dev, idx, gUISurface);
			}
			return gOrigD3DSetRT(dev, idx, surf);
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DSetDS(IDirect3DDevice9* dev, IDirect3DSurface9* surf)
		{
			if (gInUIRender && !gInInternalRT && surf && gUIDepth && surf == gCurrentOrigDS)
			{
				if (gRTRedirectLogCount < 10)
				{
					++gRTRedirectLogCount;
					Log("SetDS(inUI) redirected origDS %p -> gUIDepth %p", surf, gUIDepth);
				}
				return gOrigD3DSetDS(dev, gUIDepth);
			}
			return gOrigD3DSetDS(dev, surf);
		}

		bool ByteContainsAscii(const uint8_t* buf, size_t len, const char* needle)
		{
			size_t nlen = strlen(needle);
			if (!buf || len < nlen || nlen == 0) return false;
			for (size_t i = 0; i <= len - nlen; ++i)
			{
				if (memcmp(buf + i, needle, nlen) == 0) return true;
			}
			return false;
		}

		bool IsMinimapPixelShader(IDirect3DPixelShader9* ps)
		{
			if (!ps) return false;
			if (ps == gMinimapPS) return true;
			for (int i = 0; i < gCheckedNonMinimapPSCount; ++i)
				if (gCheckedNonMinimapPS[i] == ps) return false;

			UINT sz = 0;
			if (FAILED(ps->GetFunction(nullptr, &sz)) || sz == 0 || sz > 65536) return false;
			std::vector<uint8_t> buf(sz);
			if (FAILED(ps->GetFunction(buf.data(), &sz))) return false;

			if (ByteContainsAscii(buf.data(), sz, "Sampler0") && ByteContainsAscii(buf.data(), sz, "Sampler1"))
			{
				gMinimapPS = ps;
				return true;
			}
			if (gCheckedNonMinimapPSCount < 16)
				gCheckedNonMinimapPS[gCheckedNonMinimapPSCount++] = ps;
			return false;
		}

		struct UIScopedDrawFix
		{
			IDirect3DDevice9* dev = nullptr;
			bool restoredAlpha = false;
			DWORD origSep = 0, origSBA = 0, origDBA = 0;
			bool restoredMM = false;
			float origMM[8] = {};

			UIScopedDrawFix(IDirect3DDevice9* d, bool checkMinimap)
			{
				if (!gInUIRender || !IsScalingActive() || !d) return;
				dev = d;

				// 1. Exact Porter-Duff OVER alpha into transparent gUISurface:
				// Spore renders straight alpha (SRCALPHA, INVSRCALPHA). Without separate alpha blend,
				// drawing a translucent glow/halo over an opaque background punches dst.a < 1.0
				// (dst.a = a*a + 1*(1-a)), causing the 3D scene to bleed through loading screens/UI!
				DWORD ab = 0, sb = 0, db = 0, sep = 0;
				dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &ab);
				dev->GetRenderState(D3DRS_SRCBLEND, &sb);
				dev->GetRenderState(D3DRS_DESTBLEND, &db);
				dev->GetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, &sep);
				if (ab && sb == D3DBLEND_SRCALPHA && db == D3DBLEND_INVSRCALPHA && !sep)
				{
					dev->GetRenderState(D3DRS_SRCBLENDALPHA, &origSBA);
					dev->GetRenderState(D3DRS_DESTBLENDALPHA, &origDBA);
					origSep = sep;
					dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
					dev->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
					dev->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
					restoredAlpha = true;
				}

				// 2. Fix ui_material_minimap mask UVs (c96/c97):
				// Spore computes c96/c97 by dividing virtual window coords by the physical backbuffer
				// (2880x1800) instead of virtual UI size (1440x900), clipping the minimap at x=180 real px.
				if (checkMinimap && gVirtualW >= 100.0f && gVirtualH >= 100.0f)
				{
					IDirect3DPixelShader9* ps = nullptr;
					dev->GetPixelShader(&ps);
					if (ps)
					{
						if (IsMinimapPixelShader(ps) && SUCCEEDED(dev->GetVertexShaderConstantF(96, origMM, 2)))
						{
							float w = origMM[2] - origMM[0];
							float h = origMM[3] - origMM[1];
							if (w > 0.001f && h > 0.001f &&
								std::fabs(origMM[6]) < 1e-4f && std::fabs(origMM[7]) < 1e-4f &&
								std::fabs(origMM[4] * w - 1.0f) < 0.02f &&
								std::fabs(origMM[5] * h - 1.0f) < 0.02f)
							{
								float sX = gLastRealW / gVirtualW;
								float sY = gLastRealH / gVirtualH;
								float fixed[8] = {
									(origMM[0] + 1.0f) * sX - 1.0f,
									1.0f - (1.0f - origMM[1]) * sY,
									(origMM[2] + 1.0f) * sX - 1.0f,
									1.0f - (1.0f - origMM[3]) * sY,
									origMM[4] / sX,
									origMM[5] / sY,
									origMM[6],
									origMM[7]
								};
								dev->SetVertexShaderConstantF(96, fixed, 2);
								restoredMM = true;
								if (!gLoggedMinimapFix)
								{
									gLoggedMinimapFix = true;
									Log("MinimapFix applied (sX=%.3f sY=%.3f): c96=(%.4f,%.4f,%.4f,%.4f)->(%.4f,%.4f,%.4f,%.4f) c97=(%.4f,%.4f)->(%.4f,%.4f)",
										sX, sY,
										origMM[0], origMM[1], origMM[2], origMM[3],
										fixed[0], fixed[1], fixed[2], fixed[3],
										origMM[4], origMM[5], fixed[4], fixed[5]);
								}
							}
						}
						ps->Release();
					}
				}
			}

			~UIScopedDrawFix()
			{
				if (!dev) return;
				if (restoredMM)
				{
					dev->SetVertexShaderConstantF(96, origMM, 2);
				}
				if (restoredAlpha)
				{
					dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, origSep);
					dev->SetRenderState(D3DRS_SRCBLENDALPHA, origSBA);
					dev->SetRenderState(D3DRS_DESTBLENDALPHA, origDBA);
				}
			}
		};

		HRESULT STDMETHODCALLTYPE Hooked_D3DDrawPrim(IDirect3DDevice9* dev, D3DPRIMITIVETYPE pt, UINT start, UINT count)
		{
			LogDrawState(dev, "DrawPrim", count, false);
			UIScopedDrawFix fix(dev, false);
			HRESULT hr = gOrigD3DDrawPrim(dev, pt, start, count);
			LogDrawState(dev, "DrawPrim", count, true);
			return hr;
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DDrawIdxPrim(IDirect3DDevice9* dev, D3DPRIMITIVETYPE pt, INT baseV, UINT minV, UINT numV, UINT startI, UINT count)
		{
			LogDrawState(dev, "DrawIdxPrim", count, false, baseV, minV, numV, startI);
			UIScopedDrawFix fix(dev, count == 2 && numV == 4);
			HRESULT hr = gOrigD3DDrawIdxPrim(dev, pt, baseV, minV, numV, startI, count);
			LogDrawState(dev, "DrawIdxPrim", count, true, baseV, minV, numV, startI);
			return hr;
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DDrawPrimUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE pt, UINT count, const void* data, UINT stride)
		{
			LogDrawState(dev, "DrawPrimUP", count, false);
			UIScopedDrawFix fix(dev, false);
			HRESULT hr = gOrigD3DDrawPrimUP(dev, pt, count, data, stride);
			LogDrawState(dev, "DrawPrimUP", count, true);
			return hr;
		}

		HRESULT STDMETHODCALLTYPE Hooked_D3DDrawIdxPrimUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE pt, UINT minV, UINT numV, UINT count, const void* idx, D3DFORMAT fmt, const void* data, UINT stride)
		{
			LogDrawState(dev, "DrawIdxPrimUP", count, false);
			UIScopedDrawFix fix(dev, false);
			HRESULT hr = gOrigD3DDrawIdxPrimUP(dev, pt, minV, numV, count, idx, fmt, data, stride);
			LogDrawState(dev, "DrawIdxPrimUP", count, true);
			return hr;
		}

		void EnsureD3DResetHooked(IDirect3DDevice9* dev)
		{
			if (gResetHooked || !dev) return;
			void** vt = *reinterpret_cast<void***>(dev);
			if (!vt || !vt[16] || !vt[17] || !vt[47]) return;

			gOrigD3DReset = reinterpret_cast<D3DResetFn>(vt[16]);
			gOrigD3DPresent = reinterpret_cast<D3DPresentFn>(vt[17]);
			gOrigD3DStretchRect = reinterpret_cast<D3DStretchRectFn>(vt[34]);
			gOrigD3DColorFill = reinterpret_cast<D3DColorFillFn>(vt[35]);
			gOrigD3DSetRT = reinterpret_cast<D3DSetRTFn>(vt[37]);
			gOrigD3DSetDS = reinterpret_cast<D3DSetDSFn>(vt[39]);
			gOrigD3DClear = reinterpret_cast<D3DClearFn>(vt[43]);
			gOrigD3DSetViewport = reinterpret_cast<D3DSetViewportFn>(vt[47]);
			gOrigD3DDrawPrim = reinterpret_cast<D3DDrawPrimFn>(vt[81]);
			gOrigD3DDrawIdxPrim = reinterpret_cast<D3DDrawIdxPrimFn>(vt[82]);
			gOrigD3DDrawPrimUP = reinterpret_cast<D3DDrawPrimUPFn>(vt[83]);
			gOrigD3DDrawIdxPrimUP = reinterpret_cast<D3DDrawIdxPrimUPFn>(vt[84]);
			DetourTransactionBegin();
			DetourUpdateThread(GetCurrentThread());
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DReset), Hooked_D3DReset);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DPresent), Hooked_D3DPresent);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DStretchRect), Hooked_D3DStretchRect);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DColorFill), Hooked_D3DColorFill);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DSetRT), Hooked_D3DSetRT);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DSetDS), Hooked_D3DSetDS);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DClear), Hooked_D3DClear);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DSetViewport), Hooked_D3DSetViewport);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DDrawPrim), Hooked_D3DDrawPrim);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DDrawIdxPrim), Hooked_D3DDrawIdxPrim);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DDrawPrimUP), Hooked_D3DDrawPrimUP);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigD3DDrawIdxPrimUP), Hooked_D3DDrawIdxPrimUP);
			LONG err = DetourTransactionCommit();
			if (err == NO_ERROR)
			{
				gResetHooked = true;
				Log("Hooked D3D9 Reset/Present/SetViewport + probe tracer (Clear/Fill/Stretch/RT/Draw*).");
			}
			else
			{
				Log("WARNING: Failed to hook D3D9 vtable (err=%ld).", err);
			}
		}

		bool EnsureRenderTargets(IDirect3DDevice9* dev, UINT w, UINT h)
		{
			if (!dev || w < 100 || h < 100) return false;
			if (gUITexture && gUISurface && gRTWidth == w && gRTHeight == h)
				return true;

			ReleaseRenderTargets();
			EnsureD3DResetHooked(dev);

			HRESULT hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &gUITexture, nullptr);
			if (FAILED(hr) || !gUITexture)
			{
				Log("ERROR: CreateTexture(%ux%u, A8R8G8B8) failed hr=0x%08X", w, h, static_cast<unsigned int>(hr));
				ReleaseRenderTargets();
				return false;
			}

			hr = gUITexture->GetSurfaceLevel(0, &gUISurface);
			if (FAILED(hr) || !gUISurface)
			{
				Log("ERROR: GetSurfaceLevel(0) failed hr=0x%08X", static_cast<unsigned int>(hr));
				ReleaseRenderTargets();
				return false;
			}

			// Optional depth/stencil for any 3D previews inside UI (Sporepedia/editor cards)
			hr = dev->CreateDepthStencilSurface(w, h, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &gUIDepth, nullptr);
			if (FAILED(hr))
			{
				gUIDepth = nullptr;
				Log("NOTE: CreateDepthStencilSurface(%ux%u, D24S8) failed hr=0x%08X (continuing without DS).", w, h, static_cast<unsigned int>(hr));
			}

			gRTWidth = w;
			gRTHeight = h;
			Log("Created virtual UI RenderTarget: %ux%u (depth=%p)", w, h, gUIDepth);
			return true;
		}

		void EnsureDefaultIni()
		{
			DWORD attrs = GetFileAttributesA(gIniPath);
			if (attrs != INVALID_FILE_ATTRIBUTES)
				return;

			FILE* f = fopen(gIniPath, "w");
			if (!f)
				return;

			fprintf(f,
				"[UIScaler]\n"
				"; 1 = enabled, 0 = disabled\n"
				"Enabled=1\n"
				"; auto = compute scale from resolution height / TargetHeight\n"
				"; or fixed multiplier like 1.5, 2.0 (on 2880x1800, 2.0 = virtual 1440x900)\n"
				"Scale=auto\n"
				"TargetHeight=1080\n"
				"MinScale=1.0\n"
				"MaxScale=3.0\n"
				"; BlendMode: 0 = premultiplied (ONE/INVSRCALPHA), 1 = straight (SRCALPHA/INVSRCALPHA)\n"
				"BlendMode=0\n"
				"; 1 = smooth linear filter, 0 = crisp nearest-neighbor\n"
				"LinearFilter=1\n"
				"; Hotkeys: Ctrl+Shift+= (+0.1), Ctrl+Shift+- (-0.1), Ctrl+Shift+0 (toggle 1.0), Ctrl+Shift+B (blend), Ctrl+Shift+D (dump)\n"
				"Hotkeys=1\n"
				"Log=1\n");
			fclose(f);
		}
	}

	void InitPaths(HMODULE hModule)
	{
		char modulePath[MAX_PATH] = {};
		GetModuleFileNameA(hModule, modulePath, MAX_PATH);
		char* lastSlash = strrchr(modulePath, '\\');
		if (!lastSlash) lastSlash = strrchr(modulePath, '/');
		if (lastSlash) *(lastSlash + 1) = '\0';

		snprintf(gIniPath, MAX_PATH, "%sSporeUIScaler.ini", modulePath);
		snprintf(gLogPath, MAX_PATH, "%sSporeUIScaler.log", modulePath);

		EnsureDefaultIni();
		LoadConfig();

		if (gConfig.logEnabled)
		{
			gLogFile = fopen(gLogPath, "w");
			Log("SporeUIScaler v32 (Sporepedia + Low-Scale Safe Fix) initialized. GameType=%s, ModAPI=%d.%d.%d",
				ModAPI::GetGameType() == ModAPI::GameType::March2017 ? "March2017" : "Disk",
				ModAPI::GetMajorVersion(),
				ModAPI::GetMinorVersion(),
				ModAPI::GetBuildVersion());
			Log("INI: enabled=%d auto=%d manual=%.2f targetH=%.0f blend=%d linear=%d hotkeys=%d",
				gConfig.enabled ? 1 : 0,
				gConfig.autoScale ? 1 : 0,
				gConfig.manualScale,
				gConfig.targetHeight,
				gConfig.blendMode,
				gConfig.linearFilter ? 1 : 0,
				gConfig.hotkeys ? 1 : 0);
		}
	}

	void Log(const char* fmt, ...)
	{
		if (!gConfig.logEnabled || !gLogFile)
			return;

		SYSTEMTIME st = {};
		GetLocalTime(&st);
		fprintf(gLogFile, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

		va_list args;
		va_start(args, fmt);
		vfprintf(gLogFile, fmt, args);
		va_end(args);

		fprintf(gLogFile, "\n");
		fflush(gLogFile);
	}

	void LoadConfig()
	{
		gConfig.enabled = GetPrivateProfileIntA("UIScaler", "Enabled", 1, gIniPath) != 0;
		gConfig.hotkeys = GetPrivateProfileIntA("UIScaler", "Hotkeys", 1, gIniPath) != 0;
		gConfig.logEnabled = GetPrivateProfileIntA("UIScaler", "Log", 1, gIniPath) != 0;
		gConfig.blendMode = GetPrivateProfileIntA("UIScaler", "BlendMode", 0, gIniPath) ? 1 : 0;
		gConfig.linearFilter = GetPrivateProfileIntA("UIScaler", "LinearFilter", 1, gIniPath) != 0;

		char buf[64] = {};
		GetPrivateProfileStringA("UIScaler", "TargetHeight", "1080", buf, sizeof(buf), gIniPath);
		float targetH = static_cast<float>(atof(buf));
		if (targetH < 240.0f) targetH = 1080.0f;
		gConfig.targetHeight = targetH;

		GetPrivateProfileStringA("UIScaler", "MinScale", "1.0", buf, sizeof(buf), gIniPath);
		gConfig.minScale = ClampFloat(static_cast<float>(atof(buf)), 0.5f, 4.0f);

		GetPrivateProfileStringA("UIScaler", "MaxScale", "3.0", buf, sizeof(buf), gIniPath);
		gConfig.maxScale = ClampFloat(static_cast<float>(atof(buf)), gConfig.minScale, 4.0f);

		GetPrivateProfileStringA("UIScaler", "Scale", "auto", buf, sizeof(buf), gIniPath);
		if (_stricmp(buf, "auto") == 0)
		{
			gConfig.autoScale = true;
		}
		else
		{
			float parsed = static_cast<float>(atof(buf));
			if (parsed >= 0.5f && parsed <= 4.0f)
			{
				gConfig.autoScale = false;
				gConfig.manualScale = ClampFloat(parsed, gConfig.minScale, gConfig.maxScale);
			}
			else
			{
				gConfig.autoScale = true;
			}
		}
	}

	void SaveConfig()
	{
		char buf[64] = {};
		WritePrivateProfileStringA("UIScaler", "Enabled", gConfig.enabled ? "1" : "0", gIniPath);
		WritePrivateProfileStringA("UIScaler", "BlendMode", gConfig.blendMode ? "1" : "0", gIniPath);
		WritePrivateProfileStringA("UIScaler", "LinearFilter", gConfig.linearFilter ? "1" : "0", gIniPath);
		if (gConfig.autoScale)
		{
			WritePrivateProfileStringA("UIScaler", "Scale", "auto", gIniPath);
		}
		else
		{
			snprintf(buf, sizeof(buf), "%.2f", gConfig.manualScale);
			WritePrivateProfileStringA("UIScaler", "Scale", buf, gIniPath);
		}
	}

	Config& GetConfig() { return gConfig; }
	float GetCurrentScale() { return gCurrentScale; }
	bool IsScalingActive() { return gConfig.enabled && std::fabs(gCurrentScale - 1.0f) > 0.001f && gVirtualW >= 100.0f && gVirtualH >= 100.0f; }

	float ComputeDesiredScale(float realW, float realH)
	{
		if (!gConfig.enabled) return 1.0f;

		float s = 1.0f;
		if (gConfig.autoScale)
		{
			if (realH > 0.0f && gConfig.targetHeight > 0.0f)
				s = realH / gConfig.targetHeight;
		}
		else
		{
			s = gConfig.manualScale;
		}

		s = ClampFloat(s, gConfig.minScale, gConfig.maxScale);
		if (std::fabs(s - 1.0f) < 0.02f) s = 1.0f;
		return s;
	}

	void GetLastRealSize(float& outW, float& outH) { outW = gLastRealW; outH = gLastRealH; }
	void SetLastRealSize(float realW, float realH) { gLastRealW = realW; gLastRealH = realH; }
	void GetVirtualSize(float& outVW, float& outVH) { outVW = gVirtualW; outVH = gVirtualH; }
	bool IsInternalResize() { return gInternalResize; }

	void ReleaseRenderTargets()
	{
		if (gStateBlock) { gStateBlock->Release(); gStateBlock = nullptr; }
		if (gQuadVB) { gQuadVB->Release(); gQuadVB = nullptr; gVBWidth = gVBHeight = 0; }
		if (gProbeSysMem) { gProbeSysMem->Release(); gProbeSysMem = nullptr; }
		if (gProbeRTSysMem) { gProbeRTSysMem->Release(); gProbeRTSysMem = nullptr; }
		if (gUIDepth) { gUIDepth->Release(); gUIDepth = nullptr; }
		if (gUISurface) { gUISurface->Release(); gUISurface = nullptr; }
		if (gUITexture) { gUITexture->Release(); gUITexture = nullptr; }
		gRTWidth = 0;
		gRTHeight = 0;
		gMinimapPS = nullptr;
		gCheckedNonMinimapPSCount = 0;
	}

	void EnsureWindowManagerHooked(UTFWin::IWindowManager* wm)
	{
		if (gWMHooked || !wm) return;

		void** vt = *reinterpret_cast<void***>(wm);
		if (!vt) return;

		if (!gLoggedVtable)
		{
			gLoggedVtable = true;
			uintptr_t exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
			Log("WindowManager=%p vtable=%p exeBase=0x%08X", wm, vt, static_cast<unsigned int>(exeBase));
			for (int i = 0; i <= 23; ++i)
			{
				uintptr_t fn = reinterpret_cast<uintptr_t>(vt[i]);
				Log("  vt[%02d] (+0x%02X): %p (rva=0x%X)", i, i * 4, vt[i], static_cast<unsigned int>(fn - exeBase));
			}
		}

		// vt[11] (+0x2C) = func11(const Math::Rectangle& area)  // UI Render
		// vt[17] (+0x44) = GetWindowAtPosition(const Math::Point& point)
		if (vt[11] && vt[17])
		{
			gOrigWMRender = reinterpret_cast<WMRenderFn>(vt[11]);
			gOrigWMGetWinAtPos = reinterpret_cast<WMGetWinAtPosFn>(vt[17]);

			DetourTransactionBegin();
			DetourUpdateThread(GetCurrentThread());
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigWMRender), Hooked_WMRender);
			DetourAttach(reinterpret_cast<PVOID*>(&gOrigWMGetWinAtPos), Hooked_WMGetWinAtPos);
			LONG err = DetourTransactionCommit();
			if (err == NO_ERROR)
			{
				gWMHooked = true;
				Log("Hooked WM::func11 (Render=%p) and WM::GetWindowAtPosition (%p).", vt[11], vt[17]);
			}
			else
			{
				Log("ERROR: DetourTransactionCommit failed (err=%ld).", err);
			}
		}
	}

	void OnWindowDisposed(UTFWin::IWindow* win)
	{
		if (!win || gOrigAreas.empty()) return;
		gOrigAreas.erase(reinterpret_cast<uintptr_t>(win));
	}

	namespace
	{
		bool RectNearlyEqual(const Math::Rectangle& a, const Math::Rectangle& b, float eps = 0.5f)
		{
			return std::fabs(a.x1 - b.x1) <= eps &&
				std::fabs(a.y1 - b.y1) <= eps &&
				std::fabs(a.x2 - b.x2) <= eps &&
				std::fabs(a.y2 - b.y2) <= eps;
		}

		// Recomputes target area from original unscaled area (never drifts / never compounds!)
		// Preserves current Y position/height for scrolling canvases and scrollbars so scrolling is never interrupted.
		bool ComputeScaledPanelRect(const Math::Rectangle& orig, const Math::Rectangle& cur, bool tracked, float realW, float realH, float vW, float vH, Math::Rectangle& outRect)
		{
			const float ow = orig.x2 - orig.x1;
			const float oh = orig.y2 - orig.y1;
			const float dx = vW - realW; // negative when scaling up, 0 at 1.0x
			const float dy = vH - realH;

			bool isFullscreen = std::fabs(orig.x1) <= 2.0f && std::fabs(orig.y1) <= 2.0f &&
				std::fabs(ow - realW) <= 6.0f && std::fabs(oh - realH) <= 6.0f;

			// Also recognize containers already sized to the virtual screen (e.g. newly opened
			// screens/HUDs at 1.1x-1.66x where vH >= realH * 0.60 or vW >= realW * 0.70!).
			// Without this, isFullHeight/isWidePanel subtracted dy/dx a SECOND time (e.g. 675 - 405 = 270!).
			bool isAlreadyVirtual = std::fabs(orig.x1) <= 2.0f && std::fabs(orig.y1) <= 2.0f &&
				std::fabs(ow - vW) <= 6.0f && std::fabs(oh - vH) <= 6.0f;

			if (isFullscreen || isAlreadyVirtual)
			{
				outRect = Math::Rectangle(0.0f, 0.0f, vW, vH);
				return true;
			}

			// Never shrink an UNTRACKED panel whose right/bottom edge already fits inside the virtual screen!
			// This keeps Sporepedia panels (e.g. 2377x1468 on 2560x1600 -> 1707x1067) shrinking properly
			// while completely preventing double-shrink on newly opened vW x vH containers at 1.1x-1.66x.
			bool overflowsW = (tracked || orig.x2 > vW + 8.0f);
			bool overflowsH = (tracked || orig.y2 > vH + 8.0f);

			bool isScrollCanvas = (oh > realH + 100.0f);
			bool isRightBar = (overflowsW && ow > 0.0f && ow <= 64.0f && oh >= realH * 0.50f &&
				orig.x1 > realW * 0.75f && orig.x2 <= realW + 64.0f);
			bool isWidePanel = (overflowsW && !isRightBar && orig.x1 >= -16.0f && orig.x1 < realW * 0.35f &&
				ow >= realW * 0.70f && ow <= realW + 64.0f);
			bool isFullHeight = (overflowsH && !isScrollCanvas && !isRightBar && orig.y1 >= -16.0f && orig.y1 < realH * 0.35f &&
				oh >= realH * 0.60f && oh <= realH + 64.0f);

			if (!isRightBar && !isWidePanel && !isFullHeight)
				return false;

			Math::Rectangle na = cur;
			if (isRightBar)
			{
				na.x1 = orig.x1 + dx;
				na.x2 = orig.x2 + dx;
				// Preserve cur.y1 / cur.y2 so scrollbar dragging/layout is untouched
			}
			else if (isWidePanel)
			{
				na.x1 = orig.x1;
				na.x2 = orig.x2 + dx;
				if (na.x2 < na.x1 + 100.0f) na.x2 = na.x1 + 100.0f;
			}

			if (isFullHeight)
			{
				na.y1 = orig.y1;
				na.y2 = orig.y2 + dy;
				if (na.y2 < na.y1 + 100.0f) na.y2 = na.y1 + 100.0f;
			}

			outRect = na;
			return true;
		}

		int ApplyLayoutScaleRecursive(UTFWin::IWindow* node, float realW, float realH, float vW, float vH, bool onlyNew, int depth)
		{
			if (!node || depth > 10) return 0;

			int changedCount = 0;
			for (UTFWin::IWindow* child : node->children())
			{
				// History stage cards container (0x351D76CA) is centered once by Spore against the
				// physical screen width (e.g. 2880 -> x1=1166) and never re-centered after virtual resize.
				if (child->GetControlID() == 0x351D76CA)
				{
					const auto& cur = child->GetArea();
					float cw = cur.x2 - cur.x1;
					if (cw > 50.0f && cw < vW - 20.0f)
					{
						float targetX1 = std::floor((vW - cw) * 0.5f + 0.5f);
						if (std::fabs(cur.x1 - targetX1) > 1.0f)
						{
							Math::Rectangle target(targetX1, cur.y1, targetX1 + cw, cur.y2);
							child->SetArea(target);
							child->Revalidate();
							child->Invalidate();
							++changedCount;
							Log("HistoryCards 0x351D76CA centered: x1 %.0f -> %.0f (w=%.0f vW=%.0f)",
								cur.x1, targetX1, cw, vW);
						}
					}
					continue;
				}

				uintptr_t key = reinterpret_cast<uintptr_t>(child);
				auto it = gOrigAreas.find(key);
				bool tracked = (it != gOrigAreas.end());

				// During background scans, never fight Spore's scrolling/animations on already-tracked windows!
				if (!(onlyNew && tracked))
				{
					const auto& cur = child->GetArea();
					Math::Rectangle orig = tracked ? it->second : cur;

					Math::Rectangle target;
					if (ComputeScaledPanelRect(orig, cur, tracked, realW, realH, vW, vH, target))
					{
						if (!tracked)
						{
							// If a newly discovered window already matches the virtual screen size,
							// record its unscaled orig as full realW x realH so future scale changes resize it cleanly.
							float ow = orig.x2 - orig.x1;
							float oh = orig.y2 - orig.y1;
							bool alreadyVirt = std::fabs(orig.x1) <= 2.0f && std::fabs(orig.y1) <= 2.0f &&
								std::fabs(ow - vW) <= 6.0f && std::fabs(oh - vH) <= 6.0f;
							gOrigAreas.emplace(key, alreadyVirt ? Math::Rectangle(0.0f, 0.0f, realW, realH) : orig);
						}

						if (!RectNearlyEqual(cur, target))
						{
							child->SetArea(target);
							child->Revalidate();
							child->Invalidate();
							++changedCount;
						}
					}
				}

				// Recurse into visible children or already-tracked/large containers
				const auto& cra = child->GetRealArea();
				if (tracked || (child->GetFlags() & UTFWin::kWinFlagVisible) ||
					(cra.x2 - cra.x1) >= realW * 0.5f || (cra.y2 - cra.y1) >= realH * 0.5f)
				{
					changedCount += ApplyLayoutScaleRecursive(child, realW, realH, vW, vH, onlyNew, depth + 1);
				}
			}

			return changedCount;
		}
	}

	int ApplyLayoutScale(UTFWin::IWindow* mainWin, float realW, float realH, float vW, float vH, bool onlyNew, bool logSummary)
	{
		if (!mainWin || realW < 640.0f || realH < 480.0f || vW < 100.0f || vH < 100.0f) return 0;

		bool prevInternal = gInternalResize;
		gInternalResize = true;
		int changed = ApplyLayoutScaleRecursive(mainWin, realW, realH, vW, vH, onlyNew, 0);
		gInternalResize = prevInternal;

		if (logSummary && changed > 0)
		{
			Log("LayoutSync: changed=%d tracked=%zu -> virtual=%.0fx%.0f (real=%.0fx%.0f)",
				changed, gOrigAreas.size(), vW, vH, realW, realH);
		}
		return changed;
	}

	void ApplyVirtualSize(UTFWin::IWindow* mainWin, float realW, float realH, bool forceRevalidate)
	{
		if (!mainWin || realW < 640.0f || realH < 480.0f) return;

		gLastRealW = realW;
		gLastRealH = realH;

		float prevVW = gVirtualW;
		float prevVH = gVirtualH;

		float desired = ComputeDesiredScale(realW, realH);
		float newVW = std::floor(realW / desired + 0.5f);
		float newVH = std::floor(realH / desired + 0.5f);

		const auto& curArea = mainWin->GetArea();
		bool scaleChanged = std::fabs(desired - gCurrentScale) > 0.001f;
		bool sizeChanged = !MatchesSize(curArea, newVW, newVH);

		gCurrentScale = desired;
		gVirtualW = newVW;
		gVirtualH = newVH;

		if (scaleChanged || sizeChanged || forceRevalidate)
		{
			gInternalResize = true;
			Math::Rectangle target(0.0f, 0.0f, newVW, newVH);
			mainWin->SetArea(target);
			mainWin->Revalidate();
			mainWin->Invalidate();
			gInternalResize = false;

			int n = ApplyLayoutScale(mainWin, realW, realH, newVW, newVH, false, false);
			Log("Applied virtual UI: scale=%.3f | backbuffer=%.0fx%.0f | virtual=%.0fx%.0f | adjusted=%d | tracked=%zu",
				gCurrentScale, realW, realH, newVW, newVH, n, gOrigAreas.size());
		}
	}

	void RefreshFromBackBuffer(bool forceRevalidate)
	{
		UTFWin::IWindowManager* wm = UTFWin::IWindowManager::Get();
		if (!wm) return;

		EnsureWindowManagerHooked(wm);

		UTFWin::IWindow* mainWin = wm->GetMainWindow();
		if (!mainWin) return;

		float realW = gLastRealW;
		float realH = gLastRealH;

		IDirect3DDevice9* dev = Graphics::RenderUtils::GetDevice();
		if (dev)
		{
			IDirect3DSurface9* backBuffer = nullptr;
			if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)) && backBuffer)
			{
				D3DSURFACE_DESC desc = {};
				if (SUCCEEDED(backBuffer->GetDesc(&desc)) && desc.Width >= 640 && desc.Height >= 480)
				{
					realW = static_cast<float>(desc.Width);
					realH = static_cast<float>(desc.Height);
				}
				backBuffer->Release();
			}
		}

		if (realW < 640.0f || realH < 480.0f)
		{
			const auto& area = mainWin->GetArea();
			realW = (area.x2 - area.x1) * gCurrentScale;
			realH = (area.y2 - area.y1) * gCurrentScale;
		}

		ApplyVirtualSize(mainWin, realW, realH, forceRevalidate);
	}

	void OnWindowManagerRender(UTFWin::IWindowManager* wm, const Math::Rectangle& area, WMRenderFn origFn, uintptr_t callerRVA)
	{
		if (gRenderLogCount < 5)
		{
			++gRenderLogCount;
			IDirect3DDevice9* dev = Graphics::RenderUtils::GetDevice();
			D3DVIEWPORT9 vp = {};
			if (dev) dev->GetViewport(&vp);
			Log("WM::func11 call #%d: area=(%.0f,%.0f-%.0f,%.0f) vp=(%u,%u %ux%u) dev=%p",
				gRenderLogCount, area.x1, area.y1, area.x2, area.y2,
				vp.X, vp.Y, vp.Width, vp.Height, dev);
		}

		if (gInUIRender || !IsScalingActive())
		{
			origFn(wm, area);
			return;
		}

		IDirect3DDevice9* dev = Graphics::RenderUtils::GetDevice();
		if (!dev)
		{
			origFn(wm, area);
			return;
		}

		UINT vW = static_cast<UINT>(gVirtualW + 0.5f);
		UINT vH = static_cast<UINT>(gVirtualH + 0.5f);
		UINT rW = static_cast<UINT>(gLastRealW + 0.5f);
		UINT rH = static_cast<UINT>(gLastRealH + 0.5f);

		if (vW < 100 || vH < 100 || rW < 640 || rH < 480)
		{
			origFn(wm, area);
			return;
		}

		IDirect3DSurface9* origRT = nullptr;
		if (FAILED(dev->GetRenderTarget(0, &origRT)) || !origRT)
		{
			origFn(wm, area);
			return;
		}

		D3DSURFACE_DESC rtDesc = {};
		origRT->GetDesc(&rtDesc);
		// Only intercept rendering directed at the full backbuffer (skip offscreen RTs/tooltips/thumbnails)
		if (rtDesc.Width < rW - 4 || rtDesc.Height < rH - 4 || rtDesc.Width > rW + 4 || rtDesc.Height > rH + 4)
		{
			if (gProbeFrameCallsLeft > 0 || gProbeNextRender)
			{
				Log("PROBE SKIPPED WM::func11 (retRVA=0x%X): rt=%p %ux%u fmt=%u (rW=%u rH=%u) area=(%.0f,%.0f-%.0f,%.0f)",
					static_cast<unsigned int>(callerRVA), origRT, rtDesc.Width, rtDesc.Height,
					static_cast<unsigned int>(rtDesc.Format), rW, rH, area.x1, area.y1, area.x2, area.y2);
			}
			origRT->Release();
			origFn(wm, area);
			return;
		}

		// Allow scaling any fullscreen A8R8G8B8/X8R8G8B8 render target (not just swapchain backBuffer,
		// so Space Stage / in-game post-processing RTs scale properly instead of shifting top-left!).
		if (rtDesc.Format != D3DFMT_A8R8G8B8 && rtDesc.Format != D3DFMT_X8R8G8B8)
		{
			origRT->Release();
			origFn(wm, area);
			return;
		}
		IDirect3DSurface9* backBuf = nullptr;
		if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuf)) && backBuf)
		{
			bool isBB = (origRT == backBuf);
			backBuf->Release();
			if (!isBB && gNonBBRTLogCount < 5)
			{
				++gNonBBRTLogCount;
				Log("NOTE: Intercepting non-backbuffer fullscreen RT %p (%ux%u fmt=%u)",
					origRT, rtDesc.Width, rtDesc.Height, static_cast<unsigned int>(rtDesc.Format));
			}
		}

		if (!EnsureRenderTargets(dev, vW, vH))
		{
			origRT->Release();
			origFn(wm, area);
			return;
		}

		IDirect3DSurface9* origDS = nullptr;
		dev->GetDepthStencilSurface(&origDS);
		D3DVIEWPORT9 origVP = {};
		dev->GetViewport(&origVP);

		if (!gStateBlock)
		{
			dev->CreateStateBlock(D3DSBT_ALL, &gStateBlock);
		}

		gInUIRender = true;
		gCurrentOrigRT = origRT;
		gCurrentOrigDS = origDS;
		++gFrameRenderCount;

		// 1. Render UI at virtual resolution into transparent A8R8G8B8 texture.
		// IMPORTANT: Do NOT Capture()/Apply() a StateBlock from *before* origFn!
		// Reverting D3D9 back to pre-origFn shaders desyncs Spore's/RenderWare's dirty-state cache,
		// causing CALL #2 to draw UI vertices with a stale 3D shader (0xFF595959 / 0xC559596A / 0xFFFFFFFF wipe!).
		gInInternalRT = true;
		dev->SetRenderTarget(0, gUISurface);
		dev->SetDepthStencilSurface(gUIDepth);
		gInInternalRT = false;

		D3DVIEWPORT9 uiVP = { 0, 0, vW, vH, 0.0f, 1.0f };
		gInInternalVP = true;
		dev->SetViewport(&uiVP);
		gInInternalVP = false;

		DWORD clearFlags = D3DCLEAR_TARGET | (gUIDepth ? (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL) : 0);
		dev->Clear(0, nullptr, clearFlags, 0x00000000, 1.0f, 0);

		Math::Rectangle fullVirtual(0.0f, 0.0f, static_cast<float>(vW), static_cast<float>(vH));
		bool traceCall = (gProbeFrameCallsLeft > 0 || gProbeNextRender);
		// Start tracing cleanly inside origFn when probing
		if (gProbeNextRender)
		{
			gProbeNextRender = false;
			gProbeFrameCallsLeft = 8;
			gProbeCallIndex = 0;
			gProbePresentNext = true;
		}
		bool doProbe = false;
		if (gProbeFrameCallsLeft > 0)
		{
			doProbe = true;
			--gProbeFrameCallsLeft;
			++gProbeCallIndex;
			Log("PROBE CALL #%d (retRVA=0x%X): area=(%.0f,%.0f-%.0f,%.0f) scale=%.2f blend=%d scaleVP=%d origRT=%p fmt=%u vp=(%u,%u %ux%u)",
				gProbeCallIndex, static_cast<unsigned int>(callerRVA), area.x1, area.y1, area.x2, area.y2,
				gCurrentScale, gConfig.blendMode, gScaleSubViewports ? 1 : 0,
				origRT, static_cast<unsigned int>(rtDesc.Format),
				origVP.X, origVP.Y, origVP.Width, origVP.Height);
			gProbeTraceCount = 0;
			gInProbeOrig = true;
		}

		origFn(wm, fullVirtual);
		gInProbeOrig = false;

		// Sanity check: did Spore leave a different render target bound inside origFn?
		IDirect3DSurface9* afterRT = nullptr;
		if (SUCCEEDED(dev->GetRenderTarget(0, &afterRT)) && afterRT)
		{
			if (afterRT != gUISurface && !gLoggedRTMismatch)
			{
				gLoggedRTMismatch = true;
				Log("WARNING: origFn changed RT from gUISurface (%p) to %p!", gUISurface, afterRT);
			}
			afterRT->Release();
		}

		if (doProbe)
		{
			ProbeSurface(dev, "gUISurface", gUISurface, gProbeSysMem, vW, vH, D3DFMT_A8R8G8B8);
		}

		// Capture the EXACT post-origFn D3D9 state so our quad blit restores what Spore's state cache expects!
		if (gStateBlock)
		{
			gStateBlock->Capture();
		}

		// 2. Restore original backbuffer & composite scaled UI quad across the FULL render target.
		// Spore can invoke WM::func11 while a 3D sub-viewport is still bound (e.g. Editor hovered
		// part preview vp=(796,699 302x302) before drawing the tooltip layer!). Blitting with origVP
		// squished the entire 1371x857 tooltip layer into that 302x302 square!
		gInInternalRT = true;
		dev->SetRenderTarget(0, origRT);
		dev->SetDepthStencilSurface(origDS);
		gInInternalRT = false;
		D3DVIEWPORT9 fullVP = { 0, 0, rtDesc.Width, rtDesc.Height, 0.0f, 1.0f };
		gInInternalVP = true;
		dev->SetViewport(&fullVP);
		gInInternalVP = false;

		if (doProbe)
		{
			ProbeSurface(dev, "bbBefore", origRT, gProbeRTSysMem, rtDesc.Width, rtDesc.Height, rtDesc.Format);
		}

		DWORD filter = gConfig.linearFilter ? D3DTEXF_LINEAR : D3DTEXF_POINT;
		dev->SetTexture(0, gUITexture);
		dev->SetTexture(1, nullptr);
		dev->SetTexture(2, nullptr);
		dev->SetTexture(3, nullptr);
		dev->SetSamplerState(0, D3DSAMP_MINFILTER, filter);
		dev->SetSamplerState(0, D3DSAMP_MAGFILTER, filter);
		dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
		dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
		dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

		dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
		dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
		dev->SetRenderState(D3DRS_ZENABLE, FALSE);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
		dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0F);
		dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
		dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
		dev->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		dev->SetRenderState(D3DRS_SRCBLEND, gConfig.blendMode == 0 ? D3DBLEND_ONE : D3DBLEND_SRCALPHA);
		dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);

		if (EnsureBlitShaders(dev) && EnsureQuadVB(dev, rtDesc.Width, rtDesc.Height))
		{
			dev->SetIndices(nullptr);
			dev->SetVertexDeclaration(gQuadDecl);
			dev->SetStreamSource(0, gQuadVB, 0, sizeof(ShaderQuadVertex));
			dev->SetVertexShader(gQuadVS);
			dev->SetPixelShader(gQuadPS);
			dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
		}
		else
		{
			float qw = static_cast<float>(rtDesc.Width);
			float qh = static_cast<float>(rtDesc.Height);
			const float half = -0.5f;
			QuadVertex verts[4] = {
				{ half,      half,      0.0f, 1.0f, 0.0f, 0.0f },
				{ qw + half, half,      0.0f, 1.0f, 1.0f, 0.0f },
				{ half,      qh + half, 0.0f, 1.0f, 0.0f, 1.0f },
				{ qw + half, qh + half, 0.0f, 1.0f, 1.0f, 1.0f },
			};
			dev->SetVertexDeclaration(nullptr);
			dev->SetStreamSource(0, nullptr, 0, 0);
			dev->SetIndices(nullptr);
			dev->SetVertexShader(nullptr);
			dev->SetPixelShader(nullptr);
			dev->SetFVF(kQuadFVF);
			dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
			dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
			dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
			dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
			dev->SetTextureStageState(0, D3DTSS_RESULTARG, D3DTA_CURRENT);
			dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
			dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
			dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
			dev->SetRenderState(D3DRS_LIGHTING, FALSE);
			dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(QuadVertex));
		}

		dev->SetTexture(0, nullptr);

		if (doProbe)
		{
			ProbeSurface(dev, "bbAfter", origRT, gProbeRTSysMem, rtDesc.Width, rtDesc.Height, rtDesc.Format);
		}

		if (gStateBlock)
		{
			gStateBlock->Apply();
		}
		// Restore origVP AFTER Apply() because gStateBlock captured uiVP inside origFn
		gInInternalVP = true;
		dev->SetViewport(&origVP);
		gInInternalVP = false;

		origRT->Release();
		if (origDS) origDS->Release();

		gCurrentOrigRT = nullptr;
		gCurrentOrigDS = nullptr;
		gInUIRender = false;
	}

	UTFWin::IWindow* OnGetWindowAtPosition(UTFWin::IWindowManager* wm, const Math::Point& pt, WMGetWinAtPosFn origFn)
	{
		if (gHitLogCount < 5)
		{
			++gHitLogCount;
			Log("GetWindowAtPosition #%d: (%.1f,%.1f) scale=%.2f", gHitLogCount, pt.x, pt.y, gCurrentScale);
		}
		return origFn(wm, pt);
	}

	void SetManualScale(float newScale, bool save)
	{
		gConfig.enabled = true;
		gConfig.autoScale = false;
		gConfig.manualScale = ClampFloat(newScale, 0.5f, 4.0f);
		if (gConfig.manualScale > 1.05f) gSavedToggleScale = gConfig.manualScale;
		if (save) SaveConfig();
		RefreshFromBackBuffer(true);
	}

	void SetAutoScale(bool save)
	{
		gConfig.enabled = true;
		gConfig.autoScale = true;
		if (save) SaveConfig();
		RefreshFromBackBuffer(true);
	}

	void DumpState(bool toConsole)
	{
		RequestPickLog();
		UTFWin::IWindowManager* wm = UTFWin::IWindowManager::Get();
		UTFWin::IWindow* mainWin = wm ? wm->GetMainWindow() : nullptr;

		if (toConsole)
		{
			App::ConsolePrintF("SporeUIScaler v5: scale=%.2f real=%.0fx%.0f virtual=%.0fx%.0f wmHook=%d blend=%d linear=%d",
				gCurrentScale, gLastRealW, gLastRealH, gVirtualW, gVirtualH,
				gWMHooked ? 1 : 0, gConfig.blendMode, gConfig.linearFilter ? 1 : 0);
		}

		Log("DUMP: scale=%.3f real=%.0fx%.0f virtual=%.0fx%.0f wmHook=%d renderCalls=%d hitCalls=%d rt=%ux%u blend=%d linear=%d tracked=%zu",
			gCurrentScale, gLastRealW, gLastRealH, gVirtualW, gVirtualH,
			gWMHooked ? 1 : 0, gRenderLogCount, gHitLogCount, gRTWidth, gRTHeight,
			gConfig.blendMode, gConfig.linearFilter ? 1 : 0, gOrigAreas.size());

		// Mouse coordinate diagnostics (compare Win32 cursor vs WindowManager internal cursor)
		POINT screenPt = {};
		GetCursorPos(&screenPt);
		POINT clientPt = screenPt;
		RECT clientRect = {};
		if (App::Canvas::Get() && App::Canvas::Get()->GetWindow())
		{
			HWND hwnd = App::Canvas::Get()->GetWindow();
			ScreenToClient(hwnd, &clientPt);
			GetClientRect(hwnd, &clientRect);
		}
		float wmMouseX = wm ? *reinterpret_cast<float*>(reinterpret_cast<uint8_t*>(wm) + 0xBC) : -1.0f;
		float wmMouseY = wm ? *reinterpret_cast<float*>(reinterpret_cast<uint8_t*>(wm) + 0xC0) : -1.0f;
		Log("  MOUSE: screen=(%ld,%ld) client=(%ld,%ld) clientRect=%ldx%ld wmInternal=(%.1f,%.1f)",
			screenPt.x, screenPt.y, clientPt.x, clientPt.y,
			clientRect.right - clientRect.left, clientRect.bottom - clientRect.top,
			wmMouseX, wmMouseY);

		if (mainWin)
		{
			const auto& a = mainWin->GetArea();
			Log("  mainWin=%p area=(%.0f,%.0f-%.0f,%.0f)", mainWin, a.x1, a.y1, a.x2, a.y2);
			// Recursively log any visible large window (> 60% of virtual size or > realW*0.5)
			struct Dumper
			{
				static void Walk(UTFWin::IWindow* node, int depth, int& logged, float vW, float vH)
				{
					if (!node || depth > 8 || logged >= 64) return;
					for (UTFWin::IWindow* ch : node->children())
					{
						if (!(ch->GetFlags() & UTFWin::kWinFlagVisible)) continue;
						const auto& a = ch->GetArea();
						const auto& ra = ch->GetRealArea();
						float aw = a.x2 - a.x1;
						float ah = a.y2 - a.y1;
						float rw = ra.x2 - ra.x1;
						float rh = ra.y2 - ra.y1;
						bool interesting = (aw > vW + 4.0f || ah > vH + 4.0f || rw > vW + 4.0f || rh > vH + 4.0f || ra.y2 > vH - 4.0f || depth <= 2);
						if (interesting && logged < 64)
						{
							Log("  [d%d] id=0x%08X %s area=(%.0f,%.0f-%.0f,%.0f) real=(%.0f,%.0f-%.0f,%.0f)%s",
								depth, ch->GetControlID(), ch->GetComponentName(),
								a.x1, a.y1, a.x2, a.y2,
								ra.x1, ra.y1, ra.x2, ra.y2,
								(aw > vW + 4.0f || ah > vH + 4.0f || rw > vW + 4.0f || rh > vH + 4.0f) ? "  <-- OVERSIZED!" : "");
							++logged;
						}
						Walk(ch, depth + 1, logged, vW, vH);
					}
				}
			};
			int logged = 0;
			Dumper::Walk(mainWin, 0, logged, gVirtualW, gVirtualH);
			Log("  dump logged=%d entries", logged);

			// Dump Space Stage minimap (0x07393E58) parent chain and children
			UTFWin::IWindow* mm = mainWin->FindWindowByID(0x07393E58, true);
			if (mm)
			{
				Log("  MINIMAP 0x07393E58 found: %p", mm);
				UTFWin::IWindow* p = mm;
				int up = 0;
				while (p && up < 8)
				{
					const auto& pa = p->GetArea();
					const auto& pra = p->GetRealArea();
					bool tr = (gOrigAreas.find(reinterpret_cast<uintptr_t>(p)) != gOrigAreas.end());
					Log("    parent[%d] id=0x%08X %s tracked=%d flags=0x%X area=(%.0f,%.0f-%.0f,%.0f) real=(%.0f,%.0f-%.0f,%.0f)",
						up, p->GetControlID(), p->GetComponentName(), tr ? 1 : 0, p->GetFlags(),
						pa.x1, pa.y1, pa.x2, pa.y2, pra.x1, pra.y1, pra.x2, pra.y2);
					p = p->GetParent();
					++up;
				}
				int chIdx = 0;
				for (UTFWin::IWindow* ch : mm->children())
				{
					const auto& ca = ch->GetArea();
					const auto& cra = ch->GetRealArea();
					bool tr = (gOrigAreas.find(reinterpret_cast<uintptr_t>(ch)) != gOrigAreas.end());
					Log("    child[%d] id=0x%08X %s tracked=%d flags=0x%X area=(%.0f,%.0f-%.0f,%.0f) real=(%.0f,%.0f-%.0f,%.0f)",
						chIdx++, ch->GetControlID(), ch->GetComponentName(), tr ? 1 : 0, ch->GetFlags(),
						ca.x1, ca.y1, ca.x2, ca.y2, cra.x1, cra.y1, cra.x2, cra.y2);
				}
			}
			else
			{
				Log("  MINIMAP 0x07393E58 not found.");
			}

			// Dump Editor hover tooltip (0x05011AD2), History top/bottom bars, and any visible tiny/captioned window near cursor
			struct TreeDumper
			{
				static void GetCap(UTFWin::IWindow* w, char* buf, int sz)
				{
					buf[0] = '\0';
					const char16_t* cap = w->GetCaption();
					if (cap && cap[0])
						WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t*>(cap), -1, buf, sz - 1, nullptr, nullptr);
				}

				static void WalkTag(const char* tag, UTFWin::IWindow* w, int depth, int& count, int maxCount, float px, float py)
				{
					if (!w || depth > 6 || count >= maxCount) return;
					const auto& a = w->GetArea();
					const auto& ra = w->GetRealArea();
					float gx1 = px + ra.x1, gy1 = py + ra.y1, gx2 = px + ra.x2, gy2 = py + ra.y2;
					char capBuf[128] = {};
					GetCap(w, capBuf, sizeof(capBuf));
					Log("  %s[d%d] id=0x%08X %s flags=0x%X area=(%.0f,%.0f-%.0f,%.0f) real=(%.0f,%.0f-%.0f,%.0f) abs=(%.0f,%.0f-%.0f,%.0f) cap='%s'",
						tag, depth, w->GetControlID(), w->GetComponentName() ? w->GetComponentName() : "(null)", w->GetFlags(),
						a.x1, a.y1, a.x2, a.y2, ra.x1, ra.y1, ra.x2, ra.y2, gx1, gy1, gx2, gy2, capBuf);
					++count;
					for (UTFWin::IWindow* ch : w->children())
						WalkTag(tag, ch, depth + 1, count, maxCount, gx1, gy1);
				}

				static void WalkNear(UTFWin::IWindow* w, int depth, int& count, float px, float py, float mx, float my)
				{
					if (!w || depth > 12 || count >= 64) return;
					if (depth > 0 && !(w->GetFlags() & UTFWin::kWinFlagVisible)) return;
					const auto& ra = w->GetRealArea();
					float gx1 = px + ra.x1, gy1 = py + ra.y1, gx2 = px + ra.x2, gy2 = py + ra.y2;
					if (depth > 0)
					{
						float rw = gx2 - gx1, rh = gy2 - gy1;
						float cx = (gx1 + gx2) * 0.5f, cy = (gy1 + gy2) * 0.5f;
						char capBuf[128] = {};
						GetCap(w, capBuf, sizeof(capBuf));
						bool tinyNear = (rw >= 4.0f && rw <= 160.0f && rh >= 3.0f && rh <= 60.0f &&
							std::fabs(cx - mx) <= 130.0f && std::fabs(cy - my) <= 130.0f);
						bool hasTextNear = (capBuf[0] != '\0' && std::fabs(cx - mx) <= 220.0f && std::fabs(cy - my) <= 220.0f);
						if ((tinyNear && (capBuf[0] != '\0' || (rw <= 80.0f && rh <= 24.0f))) || hasTextNear)
						{
							Log("  NEAR[d%d] id=0x%08X %s flags=0x%X abs=(%.0f,%.0f-%.0f,%.0f) sz=%.0fx%.0f cap='%s'",
								depth, w->GetControlID(), w->GetComponentName() ? w->GetComponentName() : "(null)", w->GetFlags(),
								gx1, gy1, gx2, gy2, rw, rh, capBuf);
							++count;
						}
					}
					for (UTFWin::IWindow* ch : w->children())
						WalkNear(ch, depth + 1, count, gx1, gy1, mx, my);
				}
			};

			if (UTFWin::IWindow* tt = mainWin->FindWindowByID(0x05011AD2, true))
			{
				uintptr_t exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
				Math::Point g0 = tt->ToGlobalCoordinates(Math::Point(0.0f, 0.0f));
				Math::Point g1 = tt->ToGlobalCoordinates(Math::Point(100.0f, 100.0f));
				Log("  TT_XFORM: toGlobal(0,0)=(%.2f,%.2f) toGlobal(100,100)=(%.2f,%.2f) delta=(%.2f,%.2f)",
					g0.x, g0.y, g1.x, g1.y, g1.x - g0.x, g1.y - g0.y);
				for (UTFWin::IWinProc* proc = tt->GetNextWinProc(nullptr); proc != nullptr; proc = tt->GetNextWinProc(proc))
				{
					uintptr_t vt = *reinterpret_cast<uintptr_t*>(proc);
					Log("  TT_PROC: %p vtable=0x%X (rva=0x%X)", proc, static_cast<unsigned int>(vt), static_cast<unsigned int>(vt - exeBase));
				}
				UTFWin::IDrawable* dr = tt->GetDrawable();
				if (dr)
				{
					uintptr_t vt = *reinterpret_cast<uintptr_t*>(dr);
					Log("  TT_DRAW: %p vtable=0x%X (rva=0x%X)", dr, static_cast<unsigned int>(vt), static_cast<unsigned int>(vt - exeBase));
				}
				int c = 0;
				TreeDumper::WalkTag("TT", tt, 0, c, 24, 0.0f, 0.0f);
			}
			if (UTFWin::IWindow* ht = mainWin->FindWindowByID(0x04486AE8, true))
			{
				int c = 0;
				TreeDumper::WalkTag("HIST_TOP", ht, 0, c, 40, 0.0f, 0.0f);
			}
			if (UTFWin::IWindow* hb = mainWin->FindWindowByID(0x04486B30, true))
			{
				int c = 0;
				TreeDumper::WalkTag("HIST_BOT", hb, 0, c, 24, 0.0f, 0.0f);
			}
			{
				int c = 0;
				TreeDumper::WalkNear(mainWin, 0, c, 0.0f, 0.0f, wmMouseX, wmMouseY);
				Log("  NEAR logged=%d (mouse=%.1f,%.1f)", c, wmMouseX, wmMouseY);
			}
		}
	}

	void UIScaleCheat::ParseLine(const ArgScript::Line& line)
	{
		size_t numArgs = 0;
		auto args = line.GetArgumentsRange(&numArgs, 0, 1);

		if (numArgs == 0)
		{
			DumpState(true);
			App::ConsolePrintF("Usage: uiscale <factor|auto|reset|blend|filter|reload|dump>");
			return;
		}

		const char* arg = args[0];
		if (_stricmp(arg, "auto") == 0)
		{
			SetAutoScale(true);
			App::ConsolePrintF("UI scale AUTO (%.2fx, virtual %.0fx%.0f).", gCurrentScale, gVirtualW, gVirtualH);
		}
		else if (_stricmp(arg, "reset") == 0)
		{
			SetManualScale(1.0f, true);
			App::ConsolePrintF("UI scale reset to 1.00x.");
		}
		else if (_stricmp(arg, "blend") == 0)
		{
			gConfig.blendMode = gConfig.blendMode ? 0 : 1;
			SaveConfig();
			App::ConsolePrintF("BlendMode -> %d (%s).", gConfig.blendMode, gConfig.blendMode ? "straight" : "premultiplied");
		}
		else if (_stricmp(arg, "filter") == 0)
		{
			gConfig.linearFilter = !gConfig.linearFilter;
			SaveConfig();
			App::ConsolePrintF("LinearFilter -> %d.", gConfig.linearFilter ? 1 : 0);
		}
		else if (_stricmp(arg, "reload") == 0)
		{
			LoadConfig();
			RefreshFromBackBuffer(true);
			App::ConsolePrintF("Reloaded INI (scale=%.2fx, virtual %.0fx%.0f).", gCurrentScale, gVirtualW, gVirtualH);
		}
		else if (_stricmp(arg, "dump") == 0)
		{
			DumpState(true);
		}
		else
		{
			float val = static_cast<float>(atof(arg));
			if (val < 0.5f || val > 4.0f)
			{
				App::ConsolePrintF("Invalid arg '%s'.", arg);
				return;
			}
			SetManualScale(val, true);
			App::ConsolePrintF("UI scale=%.2fx (virtual %.0fx%.0f).", gCurrentScale, gVirtualW, gVirtualH);
		}
	}

	const char* UIScaleCheat::GetDescription(ArgScript::DescriptionMode mode) const
	{
		if (mode == ArgScript::DescriptionMode::Basic)
			return "Controls SporeUIScaler v5 (Virtual UI RenderTarget).";
		return "uiscale <factor|auto|reset|blend|filter|reload|dump>";
	}

	void OnUpdate()
	{
		DWORD now = GetTickCount();
		if (now - gLastUpdateCheck < 50) return;
		gLastUpdateCheck = now;

		UTFWin::IWindowManager* wm = UTFWin::IWindowManager::Get();
		if (wm)
		{
			EnsureWindowManagerHooked(wm);
			UTFWin::IWindow* mainWin = wm->GetMainWindow();
			if (mainWin && now - gLastChildScan >= 300)
			{
				gLastChildScan = now;
				// onlyNew=true: never fight Spore's scrollbars/animations on already-tracked windows!
				ApplyLayoutScale(mainWin, gLastRealW, gLastRealH, gVirtualW, gVirtualH, true, false);
			}
		}

		if (!gConfig.hotkeys) return;

		bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
		bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
		if (!ctrl || !shift)
		{
			gPrevPlus = gPrevMinus = gPrevZero = gPrevBlend = gPrevDump = gPrevProbe = gPrevVP = false;
			return;
		}

		bool plus = ((GetAsyncKeyState(VK_OEM_PLUS) | GetAsyncKeyState(VK_ADD)) & 0x8000) != 0;
		bool minus = ((GetAsyncKeyState(VK_OEM_MINUS) | GetAsyncKeyState(VK_SUBTRACT)) & 0x8000) != 0;
		bool zero = ((GetAsyncKeyState('0') | GetAsyncKeyState(VK_NUMPAD0)) & 0x8000) != 0;
		bool blendKey = (GetAsyncKeyState('B') & 0x8000) != 0;
		bool dumpKey = (GetAsyncKeyState('D') & 0x8000) != 0;
		bool probeKey = (GetAsyncKeyState('F') & 0x8000) != 0;
		bool vpKey = (GetAsyncKeyState('V') & 0x8000) != 0;

		if (plus && !gPrevPlus)
		{
			float next = ClampFloat(gCurrentScale + 0.1f, 0.5f, 4.0f);
			Log("Hotkey + -> %.2f", next);
			SetManualScale(next, true);
		}
		if (minus && !gPrevMinus)
		{
			float next = ClampFloat(gCurrentScale - 0.1f, 0.5f, 4.0f);
			Log("Hotkey - -> %.2f", next);
			SetManualScale(next, true);
		}
		if (zero && !gPrevZero)
		{
			if (std::fabs(gCurrentScale - 1.0f) > 0.02f)
			{
				gSavedToggleScale = gCurrentScale;
				Log("Hotkey 0 -> 1.00 (saved %.2f)", gSavedToggleScale);
				SetManualScale(1.0f, true);
			}
			else
			{
				Log("Hotkey 0 -> %.2f", gSavedToggleScale);
				SetManualScale(gSavedToggleScale, true);
			}
		}
		if (blendKey && !gPrevBlend)
		{
			gConfig.blendMode = gConfig.blendMode ? 0 : 1;
			SaveConfig();
			Log("Hotkey B -> BlendMode=%d", gConfig.blendMode);
		}
		if (dumpKey && !gPrevDump)
		{
			DumpState(false);
		}
		if (probeKey && !gPrevProbe)
		{
			gProbeNextRender = true;
			Log("Hotkey F -> probe armed.");
		}
		if (vpKey && !gPrevVP)
		{
			gScaleSubViewports = !gScaleSubViewports;
			Log("Hotkey V -> ScaleSubViewports=%d", gScaleSubViewports ? 1 : 0);
		}

		gPrevPlus = plus;
		gPrevMinus = minus;
		gPrevZero = zero;
		gPrevBlend = blendKey;
		gPrevDump = dumpKey;
		gPrevProbe = probeKey;
		gPrevVP = vpKey;
	}

	void RequestPickLog()
	{
		gPickBurstLeft = 8;
		gPickBurstUntil = GetTickCount() + 3000;
	}

	bool ShouldLogPick()
	{
		if (gPickBurstLeft <= 0) return false;
		if (GetTickCount() > gPickBurstUntil) { gPickBurstLeft = 0; return false; }
		--gPickBurstLeft;
		return true;
	}

	void OnInitialize()
	{
		CheatManager.AddCheat("uiscale", new UIScaleCheat());
		RefreshFromBackBuffer(false);
		Log("Registered cheat 'uiscale'.");
	}

	void OnDispose()
	{
		ReleaseRenderTargets();
		if (gQuadVS) { gQuadVS->Release(); gQuadVS = nullptr; }
		if (gQuadPS) { gQuadPS->Release(); gQuadPS = nullptr; }
		if (gQuadDecl) { gQuadDecl->Release(); gQuadDecl = nullptr; }
		if (gLogFile)
		{
			Log("SporeUIScaler shutting down.");
			fclose(gLogFile);
			gLogFile = nullptr;
		}
	}
}
