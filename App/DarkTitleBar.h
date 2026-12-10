#pragma once

struct GLFWwindow;

namespace DarkTitleBar
{
	// Applies the Windows immersive dark-mode title bar to one native Comet window.
	// Other platforms have no equivalent here, so the call is a no-op there.
	void Apply(GLFWwindow* window, bool dark);
}
