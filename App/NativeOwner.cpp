#include "NativeOwner.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#if defined(_WIN32)
#include <windows.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

void SetNativeOwner(GLFWwindow* child, GLFWwindow* parent)
{
#if defined(_WIN32)
	SetWindowLongPtr(glfwGetWin32Window(child), GWLP_HWNDPARENT,
		(LONG_PTR)glfwGetWin32Window(parent));
#else
	(void)child;
	(void)parent;
#endif
}
