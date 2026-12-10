#include "DarkTitleBar.h"

#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include <windows.h>

namespace
{
	using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);

	DwmSetWindowAttributeFn GetDwmSetWindowAttribute()
	{
		static DwmSetWindowAttributeFn fn = []() -> DwmSetWindowAttributeFn
		{
			// Loaded at runtime so older Windows installs without dwmapi simply keep
			// the normal title bar instead of failing to start.
			HMODULE dwmapi = LoadLibraryW(L"dwmapi.dll");
			if (dwmapi == nullptr) return nullptr;

			return (DwmSetWindowAttributeFn)GetProcAddress(dwmapi, "DwmSetWindowAttribute");
		}();

		return fn;
	}
}
#endif

void DarkTitleBar::Apply(GLFWwindow* window, bool dark)
{
#if defined(_WIN32)
	if (window == nullptr) return;

	HWND hwnd = glfwGetWin32Window(window);
	if (hwnd == nullptr) return;

	DwmSetWindowAttributeFn setAttribute = GetDwmSetWindowAttribute();
	if (setAttribute == nullptr) return;

	BOOL value = dark ? TRUE : FALSE;

	// 20 is DWMWA_USE_IMMERSIVE_DARK_MODE on current Windows 10/11; 19 is the
	// attribute number used by the first Windows 10 builds that supported it.
	if (FAILED(setAttribute(hwnd, 20, &value, sizeof(value))))
		setAttribute(hwnd, 19, &value, sizeof(value));

	// Repaint the non-client area so the title bar changes immediately instead of
	// waiting for the next activation or resize.
	SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
		SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
#else
	(void)window;
	(void)dark;
#endif
}
