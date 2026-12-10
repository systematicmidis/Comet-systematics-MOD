#pragma once

struct GLFWwindow;
void SetNativeOwner(GLFWwindow* child, GLFWwindow* parent);

// Hands activation back to an owned window's owner just before the child is destroyed.
// Windows does not reliably reactivate the owner when a dialog closes, which leaves the main
// Comet window behind whatever else is open until the user clicks it on the taskbar.
void RestoreOwnerFocus(GLFWwindow* child, GLFWwindow* parent);