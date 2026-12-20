#pragma once

#include "stdafx.h"

namespace UIScaler
{
	struct Config
	{
		bool enabled = true;
		bool autoScale = true;
		float manualScale = 2.0f;
		float targetHeight = 1080.0f;
		float minScale = 1.0f;
		float maxScale = 3.0f;
		int blendMode = 0; // 0 = premultiplied (ONE, INVSRCALPHA), 1 = straight (SRCALPHA, INVSRCALPHA)
		bool linearFilter = true;
		bool hotkeys = true;
		bool logEnabled = true;
	};

	void InitPaths(HMODULE hModule);
	void LoadConfig();
	void SaveConfig();
	void Log(const char* fmt, ...);

	Config& GetConfig();
	float GetCurrentScale();
	float ComputeDesiredScale(float realW, float realH);
	void GetLastRealSize(float& outW, float& outH);
	void SetLastRealSize(float realW, float realH);
	void GetVirtualSize(float& outVW, float& outVH);
	bool IsScalingActive();

	bool IsInternalResize();
	void OnWindowDisposed(UTFWin::IWindow* win);
	void EnsureWindowManagerHooked(UTFWin::IWindowManager* wm);
	int ApplyLayoutScale(UTFWin::IWindow* mainWin, float realW, float realH, float vW, float vH, bool onlyNew, bool logSummary);
	void ApplyVirtualSize(UTFWin::IWindow* mainWin, float realW, float realH, bool forceRevalidate = true);
	void RefreshFromBackBuffer(bool forceRevalidate = false);
	void SetManualScale(float newScale, bool save = true);
	void SetAutoScale(bool save = true);
	void DumpState(bool toConsole = true);

	void ReleaseRenderTargets();
	void OnWindowManagerRender(UTFWin::IWindowManager* wm, const Math::Rectangle& area, void(__thiscall* origFn)(UTFWin::IWindowManager*, const Math::Rectangle&), uintptr_t callerRVA = 0);
	UTFWin::IWindow* OnGetWindowAtPosition(UTFWin::IWindowManager* wm, const Math::Point& pt, UTFWin::IWindow*(__thiscall* origFn)(UTFWin::IWindowManager*, const Math::Point&));
	bool ShouldLogPick();
	void RequestPickLog();

	void OnUpdate();
	void OnInitialize();
	void OnDispose();

	class UIScaleCheat : public ArgScript::ICommand
	{
	public:
		void ParseLine(const ArgScript::Line& line) override;
		const char* GetDescription(ArgScript::DescriptionMode mode) const override;
	};
}
