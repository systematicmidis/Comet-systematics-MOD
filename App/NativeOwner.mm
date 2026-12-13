// for apple/mac osx support... i dunno

#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#import <Cocoa/Cocoa.h>

#include "NativeOwner.h"

void SetNativeOwner(GLFWwindow* child, GLFWwindow* parent)
{
	[glfwGetCocoaWindow(parent) addChildWindow:glfwGetCocoaWindow(child) ordered:NSWindowAbove];
}

// Cocoa already brings the owner forward when a child window closes, so there is nothing to do.
// The call stays in WindowSystem so both platforms share the same code path.
void RestoreOwnerFocus(GLFWwindow* child, GLFWwindow* parent)
{
	(void)child;
	(void)parent;
}