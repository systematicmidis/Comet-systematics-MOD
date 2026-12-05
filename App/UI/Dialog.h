#pragma once

#include "imgui.h"
#include "App/WindowSystem.h"

#include <string>

// A dialog is "content + the native window it lives in". There is no registry: whoever owns the
// dialog (MainWindow) holds it as a plain member and calls Attach() once.
class Dialog
{
public:
	Dialog(const std::string& dlgId) : dlgId(dlgId) {}
	virtual ~Dialog()
	{
		if (window)
		{
			// the Window outlives us; don't let it call back into a dead Dialog
			window->SetOnClosed(nullptr);
			window->SetContent(nullptr);
			window->Close();
			window = nullptr;
		}
	}

	virtual const char* GetTitle() = 0;
	virtual void DrawContent() = 0;
	virtual ImVec2 GetInitialSize() { return ImVec2(0, 0); } // (0,0) = fit to content
	virtual bool IsModal() { return true; }
	virtual void OnOpen() {}
	virtual void OnRegister() {}

	// called once by the owner after construction
	void Attach(WindowSystem* ws, Window* parent)
	{
		system = ws;
		ownerWindow = parent;
		OnRegister();
	}

	void Open()
	{
		const char* title = GetTitle();
		const std::string windowTitle = title ? title : dlgId;

		if (window && !window->ShouldClose())
		{
			window->SetTitle(windowTitle);
			window->Focus();
			return;
		}

		if (window)
		{
			// The old window is closing but has not been reaped yet. Let it finish without
			// calling back into us, then open a fresh one for the new content.
			window->SetOnClosed(nullptr);
			window->SetContent(nullptr);
			window = nullptr;
		}
		if (!system) return;

		const ImVec2 size = GetInitialSize();
		WindowState s;
		s.title = windowTitle;
		s.modal = IsModal();
		s.fitToContent = size.x <= 0.f || size.y <= 0.f;
		s.resizable = !s.fitToContent;
		s.width = s.fitToContent ? 420 : (int)size.x;
		s.height = s.fitToContent ? 160 : (int)size.y;

		window = system->OpenWindow(std::move(s), ownerWindow);
		if (!window) return;

		window->SetContent([this]() { DrawContent(); });
		window->SetOnClosed([this]() { window = nullptr; });
		OnOpen();
	}

	// safe to call from inside DrawContent: the window is destroyed at the end of the frame
	void Close()
	{
		if (window) window->Close();
	}

	bool IsOpened() const { return window != nullptr; }
	const std::string& GetID() const { return dlgId; }

protected:
	WindowSystem* system = nullptr;
	Window* ownerWindow = nullptr;
	Window* window = nullptr;
	const std::string dlgId;
};
