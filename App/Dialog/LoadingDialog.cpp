#include "LoadingDialog.h"
#include "../../MIDI/AbstractMIDILoader.h"

void LoadingDialog::OnOpen()
{
	cancelling = false;
}

void LoadingDialog::DrawContent()
{
	if (cancelling)
	{
		// The loader stops itself. Staying open until it has actually stopped makes Cancel
		// visible, and keeps a new load from starting while this one is still unwinding.
		ImGui::Text("Cancelling the load...");
		ImGui::TextDisabled("The parser stops at the next track.");
		if (!app->IsLoading())
			Close();
		return;
	}

	prog = app->GetProgress();
	if (!prog)
	{
		ImGui::Text("Waiting for load...");
	}
	else
	{
		ImGui::Text(prog->GetName().c_str());

		for (int i = 0; i < prog->GetBarCount(); i++)
		{
			double pVal = prog->GetBarValue(i);
			if (pVal > 0)
				ImGui::ProgressBar((float)pVal, ImVec2(0.0f, 0.0f));
		}

		if (ImGui::Button(TRANSLATE("dialog.cancel").c_str()))
		{
			prog->Stop();
			cancelling = true;
			std::cout << "Cancelling the load" << std::endl;
		}
	}

	if (!app->IsLoading())
	{
		Close();
	}
}
