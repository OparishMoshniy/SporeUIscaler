#include "stdafx.h"
#include "UIScaler.h"

#include <Spore\App\cAppSystem.h>
#include <Spore\App\cViewer.h>
#include <Spore\UTFWin\IWindowManager.h>
#include <Spore\UTFWin\Window.h>
#include <cmath>
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)

static int gPickLogCount = 0;
static int gPick2LogCount = 0;
static int gPick1SeenCount = 0;
static uintptr_t gPick1SeenRVAs[16] = {};
static int gPick2SeenCount = 0;
static uintptr_t gPick2SeenRVAs[16] = {};
static int gGVPSeenCount = 0;
static uintptr_t gGVPSeenRVAs[16] = {};

using ViewerGetViewportFn = void(__thiscall*)(App::cViewer*, Math::IntRectangle*);
static ViewerGetViewportFn gOrigGetViewport = nullptr;

static void __fastcall Hooked_GetViewport(App::cViewer* viewer, void* /*edx*/, Math::IntRectangle* out)
{
	gOrigGetViewport(viewer, out);
	if (!out || !UIScaler::IsScalingActive()) return;

	uintptr_t exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
	uintptr_t retRVA = reinterpret_cast<uintptr_t>(_ReturnAddress()) - exeBase;

	// Log unique callers (max 16) so we know every place calling cViewer::GetViewport
	bool seen = false;
	for (int i = 0; i < gGVPSeenCount; ++i) { if (gGVPSeenRVAs[i] == retRVA) { seen = true; break; } }
	if (!seen && gGVPSeenCount < 16)
	{
		gGVPSeenRVAs[gGVPSeenCount++] = retRVA;
		UIScaler::Log("GetViewport caller RVA=0x%X rect=(%d,%d-%d,%d)", static_cast<unsigned int>(retRVA), out->x1, out->y1, out->x2, out->y2);
	}

	// GalaxyGameEntry UI-centering callers (Editor wheel & modal popups):
	// 0x00DE87E7 -> ret RVA 0x9E87EC, 0x00DF5039 -> 0x9F503E, 0x00DFC730 -> 0x9FC735
	if (retRVA == 0x9E87EC || retRVA == 0x9F503E || retRVA == 0x9FC735)
	{
		float s = UIScaler::GetCurrentScale();
		out->x1 = static_cast<int>(out->x1 / s + 0.5f);
		out->y1 = static_cast<int>(out->y1 / s + 0.5f);
		out->x2 = static_cast<int>(out->x2 / s + 0.5f);
		out->y2 = static_cast<int>(out->y2 / s + 0.5f);
	}
}

// Undocumented cViewer::GetCameraToPoint overload at March2017 VA 0x7C45E0 (RVA 0x3C45E0),
// called directly by GalaxyGameEntry star hover/click (0xDF6490) and 5 other pickers.
using ViewerGetCameraToPoint2Fn = bool(__thiscall*)(App::cViewer*, float, float, Vector3&, Vector3&);
static ViewerGetCameraToPoint2Fn gOrigGetCameraToPoint2 = nullptr;

static bool __fastcall Hooked_GetCameraToPoint2(App::cViewer* viewer, void* /*edx*/, float x, float y, Vector3& camPos, Vector3& dir)
{
	uintptr_t exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
	uintptr_t retRVA = reinterpret_cast<uintptr_t>(_ReturnAddress()) - exeBase;

	bool newCaller = true;
	for (int i = 0; i < gPick2SeenCount; ++i) { if (gPick2SeenRVAs[i] == retRVA) { newCaller = false; break; } }
	if (newCaller && gPick2SeenCount < 16) gPick2SeenRVAs[gPick2SeenCount++] = retRVA;

	if (viewer && UIScaler::IsScalingActive() && viewer->pCamera)
	{
		float realW = 0.0f, realH = 0.0f;
		UIScaler::GetLastRealSize(realW, realH);
		float s = UIScaler::GetCurrentScale();

		if (realW >= 640.0f && realH >= 480.0f &&
			viewer->pCamera->viewport.Width >= static_cast<DWORD>(realW - 8.0f) &&
			viewer->pCamera->viewport.Height >= static_cast<DWORD>(realH - 8.0f))
		{
			// Audited across all 6 call sites in March2017 SporeApp.exe:
			//   - 0x9F64C7 (GalaxyGameEntry main-menu stars): VIRTUAL -> scale
			//   - 0x173A98, 0x17AFF8 (Editor, confirmed v23 log): VIRTUAL -> scale
			//   - 0x185AFD (Editor, same UTFWin/viewer pattern): VIRTUAL -> scale
			//   - 0x3C47FA (GetCameraToMouse2, Space Stage): reads InputMgr OS mouse -> passthrough
			//   - 0x346D9B (helper 0x746D60): unknown caller -> passthrough + log
			bool isVirtualCaller = (retRVA == 0x9F64C7 || retRVA == 0x173A98 || retRVA == 0x17AFF8 || retRVA == 0x185AFD);
			if (isVirtualCaller)
			{
				float sx = x * s;
				float sy = y * s;
				if (newCaller || gPick2LogCount < 4 || UIScaler::ShouldLogPick())
				{
					++gPick2LogCount;
					UIScaler::Log("GetCameraToPoint2 caller=0x%X (scaled): (%.1f,%.1f) -> (%.1f,%.1f) vp=%ux%u scale=%.2f",
						static_cast<unsigned int>(retRVA), x, y, sx, sy,
						viewer->pCamera->viewport.Width, viewer->pCamera->viewport.Height, s);
				}
				return gOrigGetCameraToPoint2(viewer, sx, sy, camPos, dir);
			}
			else if (newCaller || UIScaler::ShouldLogPick())
			{
				UIScaler::Log("GetCameraToPoint2 caller=0x%X (passthrough): (%.1f,%.1f) vp=%ux%u scale=%.2f",
					static_cast<unsigned int>(retRVA), x, y,
					viewer->pCamera->viewport.Width, viewer->pCamera->viewport.Height, s);
			}
		}
	}
	return gOrigGetCameraToPoint2(viewer, x, y, camPos, dir);
}

using ViewerGetCameraToPointFn = bool(__thiscall*)(App::cViewer*, float, float, Vector3&, Vector3&);
static ViewerGetCameraToPointFn gOrigGetCameraToPoint = nullptr;

static bool __fastcall Hooked_GetCameraToPoint(App::cViewer* viewer, void* /*edx*/, float x, float y, Vector3& cameraPosition, Vector3& direction)
{
	uintptr_t exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
	uintptr_t retRVA = reinterpret_cast<uintptr_t>(_ReturnAddress()) - exeBase;

	bool newCaller = true;
	for (int i = 0; i < gPick1SeenCount; ++i) { if (gPick1SeenRVAs[i] == retRVA) { newCaller = false; break; } }
	if (newCaller && gPick1SeenCount < 16) gPick1SeenRVAs[gPick1SeenCount++] = retRVA;

	// Audited across all 28 call sites in March2017 SporeApp.exe:
	//   - 0x3C4A0A (GetCameraToMouse): reads InputMgr OS mouse -> PHYSICAL -> passthrough
	//   - 0x17D9EF and 0x1A9E49..0x1BD8B7 (24 Editor pick/drag callers, confirmed v23 log): VIRTUAL -> scale
	//   - 0x433000 (IWindow center picker via GetArea+ToGlobal): VIRTUAL -> scale
	//   - 0xA6C999 (HandleUIMessage mouse coords): VIRTUAL -> scale
	//   - 0x23A4FF (unknown helper): passthrough + log
	if (viewer && UIScaler::IsScalingActive() && viewer->pCamera)
	{
		float realW = 0.0f, realH = 0.0f;
		UIScaler::GetLastRealSize(realW, realH);
		float s = UIScaler::GetCurrentScale();

		bool fullVP = (realW >= 640.0f && realH >= 480.0f &&
			viewer->pCamera->viewport.Width >= static_cast<DWORD>(realW - 8.0f) &&
			viewer->pCamera->viewport.Height >= static_cast<DWORD>(realH - 8.0f));

		bool isVirtualCaller = (retRVA == 0x17D9EF ||
			(retRVA >= 0x1A9E49 && retRVA <= 0x1BD8B7) ||
			retRVA == 0x433000 ||
			retRVA == 0xA6C999);

		if (fullVP && isVirtualCaller)
		{
			float sx = x * s;
			float sy = y * s;
			if (newCaller || gPickLogCount < 4 || UIScaler::ShouldLogPick())
			{
				++gPickLogCount;
				UIScaler::Log("GetCameraToPoint caller=0x%X (scaled): (%.1f,%.1f) -> (%.1f,%.1f) vp=%ux%u scale=%.2f",
					static_cast<unsigned int>(retRVA), x, y, sx, sy,
					viewer->pCamera->viewport.Width, viewer->pCamera->viewport.Height, s);
			}
			return gOrigGetCameraToPoint(viewer, sx, sy, cameraPosition, direction);
		}
		else if (newCaller || gPickLogCount < 4 || UIScaler::ShouldLogPick())
		{
			++gPickLogCount;
			UIScaler::Log("GetCameraToPoint caller=0x%X (passthrough): (%.1f,%.1f) vp=%ux%u scale=%.2f",
				static_cast<unsigned int>(retRVA), x, y,
				viewer->pCamera->viewport.Width, viewer->pCamera->viewport.Height, s);
		}
	}
	return gOrigGetCameraToPoint(viewer, x, y, cameraPosition, direction);
}

member_detour(Window_SetArea_detour, UTFWin::IWindow, void(const Math::Rectangle&))
{
	void detoured(const Math::Rectangle& area)
	{
		if (!UIScaler::IsInternalResize())
		{
			UTFWin::IWindowManager* wm = UTFWin::IWindowManager::Get();
			UTFWin::IWindow* mainWin = wm ? wm->GetMainWindow() : nullptr;

			if (mainWin)
			{
				if (this == mainWin)
				{
					float realW = area.x2 - area.x1;
					float realH = area.y2 - area.y1;

					if (realW >= 640.0f && realH >= 480.0f)
					{
						UIScaler::SetLastRealSize(realW, realH);
						float s = UIScaler::ComputeDesiredScale(realW, realH);

						if (std::fabs(s - 1.0f) > 0.001f)
						{
							float virtualW = std::floor(realW / s + 0.5f);
							float virtualH = std::floor(realH / s + 0.5f);
							Math::Rectangle scaledArea(0.0f, 0.0f, virtualW, virtualH);

							UIScaler::Log("Intercepted mainWindow->SetArea(%.0fx%.0f) -> virtual %.0fx%.0f (scale %.2f)",
								realW, realH, virtualW, virtualH, s);

							original_function(this, scaledArea);
							UIScaler::ApplyVirtualSize(mainWin, realW, realH, true);
							return;
						}
						else
						{
							original_function(this, area);
							UIScaler::ApplyVirtualSize(mainWin, realW, realH, false);
							return;
						}
					}
				}
				else if (UIScaler::IsScalingActive())
				{
					float realW = 0.0f, realH = 0.0f;
					UIScaler::GetLastRealSize(realW, realH);

					if (realW >= 640.0f && realH >= 480.0f)
					{
						float cw = area.x2 - area.x1;
						float ch = area.y2 - area.y1;
						if (std::fabs(area.x1) <= 2.0f && std::fabs(area.y1) <= 2.0f &&
							std::fabs(cw - realW) <= 6.0f && std::fabs(ch - realH) <= 6.0f &&
							mainWin->IsAncestorOf(this))
						{
							float virtualW = 0.0f, virtualH = 0.0f;
							UIScaler::GetVirtualSize(virtualW, virtualH);
							Math::Rectangle scaledChildArea(0.0f, 0.0f, virtualW, virtualH);
							original_function(this, scaledChildArea);
							return;
						}
					}
				}
			}
		}

		original_function(this, area);
	}
};

member_detour(Window_Dispose_detour, UTFWin::Window, bool())
{
	bool detoured()
	{
		UTFWin::IWindow* iwin = reinterpret_cast<UTFWin::IWindow*>(reinterpret_cast<uint8_t*>(this) + 4);
		UIScaler::OnWindowDisposed(iwin);
		return original_function(this);
	}
};

member_detour(AppSystem_Update_detour, App::IAppSystem, void(int))
{
	void detoured(int deltaTimeMS)
	{
		original_function(this, deltaTimeMS);
		UIScaler::OnUpdate();
	}
};

void Initialize()
{
	UIScaler::OnInitialize();
}

void Dispose()
{
	UIScaler::OnDispose();
}

void AttachDetours()
{
	Window_SetArea_detour::attach(GetAddress(UTFWin::Window, SetArea));
	Window_Dispose_detour::attach(GetAddress(UTFWin::Window, Dispose));
	AppSystem_Update_detour::attach(GetAddress(App::cAppSystem, Update));
	gOrigGetCameraToPoint = reinterpret_cast<ViewerGetCameraToPointFn>(GetAddress(App::cViewer, GetCameraToPoint));
	DetourAttach(reinterpret_cast<PVOID*>(&gOrigGetCameraToPoint), Hooked_GetCameraToPoint);
	UIScaler::Log("Attached direct GetCameraToPoint detour at %p.", reinterpret_cast<void*>(gOrigGetCameraToPoint));

	if (ModAPI::GetGameType() == ModAPI::GameType::March2017)
	{
		uintptr_t exeBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
		gOrigGetCameraToPoint2 = reinterpret_cast<ViewerGetCameraToPoint2Fn>(exeBase + 0x3C45E0);
		DetourAttach(reinterpret_cast<PVOID*>(&gOrigGetCameraToPoint2), Hooked_GetCameraToPoint2);
		UIScaler::Log("Attached GetCameraToPoint2 detour at %p (exeBase=0x%08X + 0x3C45E0).",
			reinterpret_cast<void*>(exeBase + 0x3C45E0), static_cast<unsigned int>(exeBase));

		gOrigGetViewport = reinterpret_cast<ViewerGetViewportFn>(exeBase + 0x3C40E0);
		DetourAttach(reinterpret_cast<PVOID*>(&gOrigGetViewport), Hooked_GetViewport);
		UIScaler::Log("Attached cViewer::GetViewport detour at %p (exeBase + 0x3C40E0).",
			reinterpret_cast<void*>(exeBase + 0x3C40E0));
	}
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
	switch (ul_reason_for_call)
	{
	case DLL_PROCESS_ATTACH:
		UIScaler::InitPaths(hModule);

		ModAPI::AddPostInitFunction(Initialize);
		ModAPI::AddDisposeFunction(Dispose);

		PrepareDetours(hModule);
		AttachDetours();
		CommitDetours();
		break;

	case DLL_PROCESS_DETACH:
	case DLL_THREAD_ATTACH:
	case DLL_THREAD_DETACH:
		break;
	}
	return TRUE;
}
