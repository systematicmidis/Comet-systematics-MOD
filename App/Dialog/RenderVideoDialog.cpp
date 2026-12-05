#include "RenderVideoDialog.h"
#include "App/Localization/Localization.h"
#include "FFmpeg/FFmpegCommandBuilder.h"
#include "Utils.h"
#include <filesystem>
#include "MIDI/MIDISequence.h"
#include "App/UI/Widgets/TimeRange.h"

#if defined(_WIN32)
#include <Windows.h>
#elif defined(__APPLE__)
#include <climits>
#include <mach-o/dyld.h>
#else
#include <climits>
#include <unistd.h>
#endif

#include "DialogMacros.h"

const char* FFMPEG_DOWNLOAD_URL = "https://ffmpeg.org/download.html";

#define CLAMP_VALUE(n,a,b) \
	if (n < a) n = a; \
	if (n > b) n = b;

void RenderVideoDialog::OnOpen()
{
	DetectFFmpeg();
}

void RenderVideoDialog::OnRegister()
{
	// gpuEncoder = std::make_unique<FFmpegGPU>();
}

void RenderVideoDialog::DetectFFmpeg()
{
#if defined(_WIN32)
	const char* ffmpegName = "ffmpeg.exe";
	const char pathSeparator = ';';
#else
	const char* ffmpegName = "ffmpeg";
	const char pathSeparator = ':';
#endif

	auto isFFmpeg = [](const std::filesystem::path& p)
	{
		std::error_code ec;
		return std::filesystem::is_regular_file(p, ec);
	};

	// next to the Comet binary
	std::filesystem::path binDir = Utils::GetExecutableDirectory();
	if (!binDir.empty() && isFFmpeg(binDir / ffmpegName))
	{
		hasFFmpeg = true;
		return;
	}

	// anywhere on PATH, which is where the render command looks for it too
	hasFFmpeg = false;
	if (const char* pathEnv = std::getenv("PATH"))
	{
		std::stringstream ss(pathEnv);
		std::string dir;
		while (std::getline(ss, dir, pathSeparator))
		{
			if (!dir.empty() && isFFmpeg(std::filesystem::path(dir) / ffmpegName))
			{
				hasFFmpeg = true;
				return;
			}
		}
	}
}

void RenderVideoDialog::DrawContent()
{
    bool hasSequence = app->hasSequence;
    bool canRender = hasSequence && hasFFmpeg;

    // Resolve a UI string from the active language, falling back to the English text.
    auto T = [this](const char* key, const char* fallback)
    {
        return app->GetLocalization()->Get(key, fallback);
    };

    SECTION_HEADER_LARGE(T("dialog.render.input", "Input").c_str());
    BEGIN_SECTION("##input")
    {
        SETUP_SECTION;

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.input.ffmpeg", "FFmpeg executable").c_str()),
            {
                if (hasFFmpeg)
                {
                    ImGui::TextUnformatted(T("dialog.render.input.ffmpeg.installed", "FFmpeg is installed!").c_str());
                }
                else
                {
                    ImGui::TextColored(
                        ImVec4(0.5f, 0.0f, 0.0f, 1.0f),
                        "%s", T("dialog.render.error.noffmpeg", "No FFmpeg found!").c_str()
                    );

                    if (ImGui::SmallButton(T("dialog.render.input.ffmpeg.get", "Get FFmpeg").c_str()))
                    {
                        Utils::OpenURL(FFMPEG_DOWNLOAD_URL);
                    }

                    ImGui::SameLine();

                    if (ImGui::SmallButton(T("dialog.render.input.ffmpeg.detect", "Detect FFmpeg").c_str()))
                    {
                        DetectFFmpeg();
                    }
                }
            });

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.input.midi", "MIDI").c_str()),
            {
                if (hasSequence)
                {
                    ImGui::TextUnformatted(T("dialog.render.input.midi.loaded", "Will render the currently loaded MIDI").c_str());
                }
                else
                {
                    ImGui::TextColored(
                        ImVec4(0.5f, 0.0f, 0.0f, 1.0f),
                        "%s", T("dialog.render.error.nomidi", "No MIDI loaded").c_str()
                    );
                }
            });

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.input.audio", "Include audio").c_str()),
            {
                ImGui::Checkbox(
                    "##includeAudio",
                    &renderSettings.includeAudio
                );

                if (renderSettings.includeAudio)
                {
                    Utils::AddFilePickerField(
                        "",
                        renderSettings.audioPath,
                        "mp3,ogg,wav,flac"
                    );
                }
            });

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.input.watermark", "Show watermark").c_str()),
            {
                ImGui::Checkbox(
                    "##showWatermark",
                    &renderSettings.showWatermark
                );
            });
    }
    END_SECTION;

    SECTION_HEADER_LARGE(T("dialog.render.output", "Output").c_str());
    BEGIN_SECTION("##output")
    {
        SETUP_SECTION;

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.output.format", "Format").c_str()),
            {
                IMGUI_RADIO_BUTTON("MP4", renderSettings.outputFormat, RenderOutputFormat::MP4); ImGui::SameLine();
                IMGUI_RADIO_BUTTON("MOV", renderSettings.outputFormat, RenderOutputFormat::MOV); ImGui::SameLine();
                IMGUI_RADIO_BUTTON("AVI", renderSettings.outputFormat, RenderOutputFormat::AVI);
            });

        SECTION_ENTRY(
            TABLE_LABEL_TOOLTIP(
                T("dialog.render.output.gpu", "GPU encoding").c_str(),
                T("dialog.render.output.gpu.tooltip", "Use hardware-accelerated FFmpeg encoders when available.").c_str()
            ),
            {
                ImGui::Checkbox(
                    "##gpuEncoding",
                    &renderSettings.useGPUEncoding
                );
            });

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.output.codec", "Codec").c_str()),
            {
                if (renderSettings.useGPUEncoding)
                {
                    if (gpuEncoder == nullptr)
                    {
                        gpuEncoder = std::make_unique<FFmpegGPU>();
                        renderSettings.gpuEncoder =
                            gpuEncoder->GetCurrentEncoder();
                    }

                    bool gpuEncoderAvailable = false;

                    if (gpuEncoder != nullptr)
                    {
                        const auto& encoderList =
                            gpuEncoder->GetEncoderList();

                        if (!encoderList.empty())
                        {
                            gpuEncoderAvailable = true;

                            for (const auto& encoder : encoderList)
                            {
                                IMGUI_RADIO_BUTTON(
                                    encoder.c_str(),
                                    renderSettings.gpuEncoder,
                                    encoder
                                );

                                ImGui::SameLine();
                            }

                            ImGui::NewLine();
                        }
                    }

                    if (!gpuEncoderAvailable)
                    {
                        ImGui::TextColored(
                            ImVec4(0.5f, 0.5f, 0.0f, 1.0f),
                            "%s", T("dialog.render.output.gpu.unavailable",
                                "GPU encoding is not currently available. Ensure FFmpeg is installed properly and your drivers are updated.").c_str()
                        );
                    }
                }
                else
                {
                    IMGUI_RADIO_BUTTON("H.264", renderSettings.codec, RenderCodec::H264); ImGui::SameLine();
                    IMGUI_RADIO_BUTTON("H.265", renderSettings.codec, RenderCodec::H265); 
                }
            });

        SECTION_ENTRY(
            TABLE_LABEL_TOOLTIP(
                T("dialog.render.output.advanced", "Advanced options").c_str(),
                T("dialog.render.output.advanced.tooltip", "Additional FFmpeg encoding options for advanced users. Only use this if you know what you're doing.").c_str()
            ),
            {
                ImGui::Checkbox("##advancedEncoding", &renderSettings.allowAdvancedEncoding);

                if (renderSettings.allowAdvancedEncoding)
                {
                    static char buf[4096];

                    strncpy(buf, renderSettings.advancedEncodingOptions.c_str(), sizeof(buf));

                    buf[sizeof(buf) - 1] = '\0';

                    if (ImGui::InputTextMultiline("##advancedOptions", buf, sizeof(buf), ImVec2(-FLT_MIN, 100)))
                    {
                        renderSettings.advancedEncodingOptions = buf;
                    }
                }
            });

        END_SECTION;
    }

    SECTION_HEADER_LARGE(T("dialog.render.encoding", "Encoding").c_str());
    BEGIN_SECTION("##encoding")
    {
        SETUP_SECTION;

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.encoding.preset", "Preset").c_str()),
            {
                if (ImGui::BeginCombo("##presetCombo", FFmpegCommandBuilder::GetPreset(renderSettings.encodingPreset)))
                {
                    for (int i = 0; i <= RenderEncodingPreset::PLACEBO; i++)
                    {
                        const char* presetName = "";

                        switch (i)
                        {
                            case RenderEncodingPreset::ULTRAFAST:
                                presetName = "ultrafast";
                                break;

                            case RenderEncodingPreset::SUPERFAST:
                                presetName = "superfast";
                                break;

                            case RenderEncodingPreset::VERYFAST:
                                presetName = "veryfast";
                                break;

                            case RenderEncodingPreset::FASTER:
                                presetName = "faster";
                                break;

                            case RenderEncodingPreset::FAST:
                                presetName = "fast";
                                break;

                            case RenderEncodingPreset::MEDIUM:
                                presetName = "medium";
                                break;

                            case RenderEncodingPreset::SLOW:
                                presetName = "slow";
                                break;

                            case RenderEncodingPreset::SLOWER:
                                presetName = "slower";
                                break;

                            case RenderEncodingPreset::VERYSLOW:
                                presetName = "veryslow";
                                break;

                            case RenderEncodingPreset::PLACEBO:
                                presetName = "placebo";
                                break;
                        }

                        bool selected = renderSettings.encodingPreset == i;

                        if (ImGui::Selectable(presetName, selected))
                        {
                            renderSettings.encodingPreset = static_cast<RenderEncodingPreset>(i);
                        }

                        if (selected) ImGui::SetItemDefaultFocus();
                    }

                    ImGui::EndCombo();
                }
            });

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.encoding.bitratemode", "Bitrate mode").c_str()),
            {
                IMGUI_RADIO_BUTTON(T("dialog.render.encoding.brm.const", "Constant").c_str(), renderSettings.encodingBitrate, RenderEncodingBitrate::CONSTANT); ImGui::SameLine();
                IMGUI_RADIO_BUTTON(T("dialog.render.encoding.brm.var", "Variable").c_str(), renderSettings.encodingBitrate, RenderEncodingBitrate::VARIABLE);
            });

        if (renderSettings.encodingBitrate == RenderEncodingBitrate::CONSTANT)
        {
            SECTION_ENTRY(SECTION_LABEL(T("dialog.render.encoding.bitrate", "Bitrate (Kbps)").c_str()),
                {
                    ImGui::InputInt("##bitrate", &renderSettings.bitrateKbps);

                    if (renderSettings.bitrateKbps < 0)
                        renderSettings.bitrateKbps = 0;
                });
        }
        else
        {
            SECTION_ENTRY(SECTION_LABEL(T("dialog.render.encoding.crf", "CRF").c_str()),
                {
                    ImGui::InputInt("##crf", &renderSettings.crf);
                    CLAMP_VALUE(renderSettings.crf, 0, 51);
                });
        }
        END_SECTION;
    }
    
    SECTION_HEADER_LARGE(T("dialog.render.rendering", "Rendering").c_str());

    BEGIN_SECTION("##rendering")
    {
        SETUP_SECTION;

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.rendering.resolution", "Resolution").c_str()),
            {
                ImGui::SetNextItemWidth(100);
                ImGui::InputInt("##width", &renderSettings.width, 0, 0);
                CLAMP_VALUE(renderSettings.width, 128, 16384);

                ImGui::SameLine();
                ImGui::Text("x");
                ImGui::SameLine();

                ImGui::SetNextItemWidth(100);
                ImGui::InputInt("##height", &renderSettings.height, 0, 0);
                CLAMP_VALUE(renderSettings.height, 128, 16384);
            });

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.rendering.framerate", "Framerate").c_str()),
            {
                ImGui::SetNextItemWidth(100);

                ImGui::InputInt("##framerate", &renderSettings.fps, 0, 0);

                if (renderSettings.fps < 1)
                    renderSettings.fps = 1;
            });

        const char* extension = "mp4";

        switch (renderSettings.outputFormat)
        {
            case RenderOutputFormat::AVI:
                extension = "avi";
                break;

            case RenderOutputFormat::MP4:
                extension = "mp4";
                break;

            case RenderOutputFormat::MOV:
                extension = "mov";
                break;
        }

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.rendering.outpath", "Output path").c_str()),
            {
                Utils::AddFilePickerField("##outPath", renderSettings.outputPath, extension, true);

                if (renderSettings.outputPath.empty())
                {
                    ImGui::TextColored(ImVec4(0.5f, 0.0f, 0.0f, 1.0f), "%s", T("dialog.render.error.nooutpath", "Please specify the video's output path.").c_str());

                    canRender = false;
                }
            });

        SECTION_ENTRY(SECTION_LABEL(T("dialog.render.rendering.mask", "Transparency mask").c_str()),
            {
                ImGui::Checkbox(
                    "##transparencyMask",
                    &renderSettings.renderTransparencyMask
                );

                if (renderSettings.renderTransparencyMask)
                {
                    Utils::AddFilePickerField("##alphaOutPath", renderSettings.maskOutputPath, extension, true);

                    if (renderSettings.maskOutputPath.empty())
                    {
                        ImGui::TextColored(ImVec4(0.5f, 0.0f, 0.0f, 1.0f), "%s", T("dialog.render.error.nooutmaskpath", "Please specify the transparency mask's output path.").c_str());
                        canRender = false;
                    }
                }
            });

        SECTION_ENTRY(TABLE_LABEL_TOOLTIP(T("dialog.render.rendering.renderrange", "Render range").c_str(), T("dialog.render.rendering.renderrange.tooltip", "Renders the MIDI at a specified time interval. Useful for sharing short previews of an entire MIDI.").c_str()),
            {
                ImGui::Checkbox("##renderRange", &renderSettings.renderRange);
                if (renderSettings.renderRange)
                {
                    MIDISequence* seq = app->GetRendererSequence();
                    double seqDuration = seq ? (double)seq->GetLength() / 1000.0 : 60.0;

                    TimeRange::Draw("##renderRange",
                        &renderSettings.rangeStart,
                        &renderSettings.rangeEnd,
                        -renderSettings.midiStartDelay,
                        seqDuration + 5.0);

                    if (renderSettings.rangeStart > renderSettings.rangeEnd)
                    {
                        ImGui::TextColored(ImVec4(0.5f, 0.0f, 0.0f, 1.0f), "%s", T("dialog.render.error.invalidrange", "Invalid render range.").c_str());
                        canRender = false;
                    }
                }
            });
        END_SECTION;
    }
   
    ImGui::Spacing();

    ImGui::BeginDisabled(!canRender);

    if (ImGui::Button(T("dialog.render.renderbtn", "Render!").c_str(), ImVec2(-FLT_MIN, 0)))
    {
        app->RenderMIDIVideo(renderSettings);
    }

    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("%s", T("dialog.render.renderbtn.tooltip",
            "Press 'esc' to cancel the render at any time. Video will be saved.").c_str());
    }

    ImGui::EndDisabled();

    if (!canRender)
    {
        ImGui::TextColored(
            ImVec4(0.5f, 0.0f, 0.0f, 1.0f),
            "%s", T("dialog.render.error", "Cannot render; check above for errors.").c_str()
        );
    }

    if (ImGui::Button(T("dialog.close", "Close").c_str()))
    {
        Close();
    }
}