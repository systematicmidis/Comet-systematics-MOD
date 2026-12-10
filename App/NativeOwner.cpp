#include "NativeOwner.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#if defined(_WIN32)
#include <windows.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#elif defined(__linux__)
#define GLFW_EXPOSE_NATIVE_X11
#endif
#include <GLFW/glfw3native.h>
#ifdef __linux__
#include <X11/Xlib.h>
#endif

void SetNativeOwner(GLFWwindow* child, GLFWwindow* parent)
{
#if defined(_WIN32)
	SetWindowLongPtr(glfwGetWin32Window(child), GWLP_HWNDPARENT,
		(LONG_PTR)glfwGetWin32Window(parent));
#elif defined(__linux__)
	if (glfwGetPlatform() == GLFW_PLATFORM_X11) // GLFW 3.4+
		XSetTransientForHint(glfwGetX11Display(), glfwGetX11Window(child),
			glfwGetX11Window(parent));
#endif
}

void RestoreOwnerFocus(GLFWwindow* child, GLFWwindow* parent)
{
#if defined(_WIN32)
	if (child == nullptr || parent == nullptr) return;

	HWND childHwnd = glfwGetWin32Window(child);
	HWND parentHwnd = glfwGetWin32Window(parent);
	if (childHwnd == nullptr || parentHwnd == nullptr) return;

	// Only when Comet still owns the foreground: a dialog that closes on its own (a finished
	// load, for example) must not pull the user back while they work in another application.
	if (GetForegroundWindow() != childHwnd) return;

	// The owner can also have been minimized or hidden along with its dialog.
	if (IsIconic(parentHwnd)) ShowWindow(parentHwnd, SW_RESTORE);
	else if (!IsWindowVisible(parentHwnd)) ShowWindow(parentHwnd, SW_SHOW);

	SetForegroundWindow(parentHwnd);
#else
	(void)child;
	(void)parent;
#endif
}