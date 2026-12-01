/**
 * @file AudioMixerPanel.cpp
 * @brief 오디오 믹서 창입니다(Window > Audio Mixer). 버스마다 피크 미터, 볼륨 페이더, 음소거, 솔로를 보이고 고치며, 이벤트와 클립을 미리 듣습니다.
 * @details 버스 상태 · 피크 표시 값 · 감시 값 · 이벤트 목록은 `AudioMixerViewModel`(Model/, ImGui 없음)이 들고, 이 창은 그리기와 클립 경로 입력란만 든다.
 */
#include "pch.h"

#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/Color.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/AudioMixer/Model/AudioMixerViewModel.h"

#include "Engine/Localization/LocalizedText.h"

#include "EngineDev/Automation/AutomationWatchRegistration.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class AudioMixerPanel
     * @brief 언리얼 Audio Mixer · 유니티 Audio Mixer 창 · Wwise Mixer 에 해당합니다. 버스 하나가 세로 띠 하나입니다.
     * @details 값은 오디오 스레드가 블록마다 게시한 사본(`AudioEngine::getBusStatuses`)에서 읽는다. 고치는 일은 게임 스레드 명령(`setBusVolume` · `setBusMuted` · `setBusSolo`)이고
     *          다음 블록(약 5 ms)에 적용된다. 사용자 볼륨은 옵션 메뉴와 같은 값이라 에디터에서 올린 소리가 게임 옵션에도 그대로 보인다.
     *          미터는 피크(절댓값 최대)를 dB 로 보이고 천천히 내려간다. 믹서 그래프 데이터를 고치면 에셋 핫 리로드(`AssetHotReloadSubsystem` → 엔진 캐시 `AudioData`)가 다시 읽어 이 창이 따라간다.
     */
    class AudioMixerPanel final : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelRegistrySubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "audiomixer";

        AudioMixerPanel();

        const utf8* getPanelTitle() const override { return "Audio Mixer"; }
        void        drawContent() override;

        /** @brief 지난 프레임에 게시된 버스 수입니다(감시 값 `Editor.AudioMixerBusCount`). */
        static uint32 getBusCount();
        /** @brief 음소거인 버스 수입니다(감시 값 `Editor.AudioMixerMutedCount`). */
        static uint32 getMutedCount();
        /** @brief 솔로인 버스 수입니다(감시 값 `Editor.AudioMixerSoloCount`). */
        static uint32 getSoloCount();
        /** @brief 이름이 `gv_editorWatchBus` 인 버스의 사용자 볼륨입니다. 없으면 -1 입니다(감시 값 `Editor.AudioMixerBusVolume`). */
        static float32 getWatchedBusVolume();

    private:
        void drawPreviewBar();
        void drawBusStrip( uint32 busIndex );

    private:
        AudioMixerViewModel                     _model;
        fixed_string<constant::buffer::kMax256> _clipPath;
    };

    namespace
    {
        struct AudioMixerPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 96.0f, 22.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            /** @brief 미터가 이 dB 보다 크면 노랑, kClipDb 보다 크면 빨강으로 그립니다. */
            static constexpr float32  kMeterWarnDb = -18.0f;
            static constexpr float32  kClipDb      = -3.0f;
            static constexpr EditorPx kStripHeight{ 150.0f };
            static constexpr EditorPx kStripWidth{ 28.0f }; ///< 볼륨 슬라이더 폭
            static constexpr EditorPx kMeterWidth{ 10.0f };

            static Color getMeterColor( float32 decibel )
            {
                if ( decibel > kClipDb )
                    return SW_THEME_COLOR( "Signal", "Error" );
                if ( decibel > kMeterWarnDb )
                    return SW_THEME_COLOR( "Signal", "Warning" );
                return SW_THEME_COLOR( "Signal", "Success" );
            }

            [[nodiscard]] static bool readBusCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( AudioMixerPanel::getBusCount() );
                return true;
            }

            [[nodiscard]] static bool readMutedCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( AudioMixerPanel::getMutedCount() );
                return true;
            }

            [[nodiscard]] static bool readSoloCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( AudioMixerPanel::getSoloCount() );
                return true;
            }

            [[nodiscard]] static bool readBusVolume( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( AudioMixerPanel::getWatchedBusVolume() );
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    AudioMixerPanel::AudioMixerPanel()
        : EditorPanel( EditorPanelOpenState::Closed, AudioMixerPanelInternal::kInitialSize )
        , _model{}
        , _clipPath{}
    {
    }

    uint32 AudioMixerPanel::getBusCount()
    {
        return AudioMixerViewModel::getWatchValues()._busCount;
    }

    uint32 AudioMixerPanel::getMutedCount()
    {
        return AudioMixerViewModel::getWatchValues()._mutedCount;
    }

    uint32 AudioMixerPanel::getSoloCount()
    {
        return AudioMixerViewModel::getWatchValues()._soloCount;
    }

    float32 AudioMixerPanel::getWatchedBusVolume()
    {
        return AudioMixerViewModel::getWatchValues()._watchedBusVolume;
    }

    void AudioMixerPanel::drawPreviewBar()
    {
        const vector<hashed_string>& listEventName = _model.getEventNames();

        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Event" ) );
        ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( 27.0f );
        const utf8* pPreview = listEventName.empty() ? "(no event library loaded)" : listEventName[_model.getSelectedEvent()].c_str();
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##AudioMixerEvent", pPreview ) )
        {
            for ( uint32 index = 0; index < listEventName.size(); ++index )
            {
                if ( EditorWidgets::drawSelectable( { listEventName[index].c_str(), index == _model.getSelectedEvent() } ) )
                    _model.selectEvent( index );
            }
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Play" ), SW_LOCKEY( "EdButton", "PostEvent" ), "Post Event" ) ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( listEventName.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Play" ), SW_LOCKEY( "EdButton", "PostEvent" ), "Post Event" ) } ) )
                _model.postSelectedEvent();
            EditorAutomationMarks::record( "audiomixer.postEvent" );
        }

        ImGui::SameLine();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Clip" ) );
        ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( 32.0f );
        (void)EditorWidgets::drawAssetPathField( "##AudioMixerClip", _clipPath, "audio/sample.wav", ".wav,.ogg", "audiomixer.clipPath" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Play" ), SW_LOCKEY( "EdButton", "PlayClip" ), "Play Clip" ) ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _clipPath.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Play" ), SW_LOCKEY( "EdButton", "PlayClip" ), "Play Clip" ) } ) )
                (void)_model.playClip( _clipPath.c_str() ); // 파일이 없으면 false 이고 엔진이 로그를 남긴다
            EditorAutomationMarks::record( "audiomixer.playClip" );
        }
    }

    void AudioMixerPanel::drawBusStrip( uint32 busIndex )
    {
        using Internal               = AudioMixerPanelInternal;
        const AudioBusStatus& status = _model.getBusStatuses()[busIndex];
        const string          name   = status._name.c_str();

        const float32 heldDb = _model.getHeldPeakDecibel( busIndex );

        {
            const EditorChromeScope groupScope = EditorChrome::beginGroup();
            // 띠는 앞 띠 옆(SameLine)에 놓여 그 줄의 글자 기준선(단추 높이)을 물려받는다 — 첫 띠만 기준선이 없어 6px 위에 그려졌다(uiaudit 26). 모든 띠를 단추 기준선에 맞춘다.
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted( name.c_str() );
            if ( heldDb < AudioMixerViewModel::kMeterFloorDb )
                ImGui::TextDisabled( "-inf dB" );
            else
                ImGui::Text( "%.1f dB", static_cast<float64>( heldDb ) );

            float32 volume = status._userVolume;
            if ( EditorWidgets::vSliderFloat( SW_WIDGET_ID( "##Volume" ), EditorSize::px( Internal::kStripWidth, Internal::kStripHeight ), &volume, 0.0f, 1.0f, "" ) )
                _model.setBusVolume( busIndex, volume );
            EditorAutomationMarks::recordFormat( "audiomixer.volume.%#", name );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "UserVolumeTheOptionsMenuValueCtrl" ) );

            ImGui::SameLine();
            const ImVec2 meterMin  = ImGui::GetCursorScreenPos();
            const ImVec2 meterSize = ImVec2{ Internal::kMeterWidth.toScreen(), Internal::kStripHeight.toScreen() };
            EditorWidgets::dummy( EditorSize::measured( meterSize ) );
            ImDrawList*  pDrawList = ImGui::GetWindowDrawList();
            const ImVec2 meterMax{ meterMin.x + meterSize.x, meterMin.y + meterSize.y };
            pDrawList->AddRectFilled( meterMin, meterMax, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "FrameBg" ) ) );
            const float32 fill = AudioMixerViewModel::computeMeterFill( heldDb );
            if ( fill > 0.0f )
            {
                const ImVec2 fillMin{ meterMin.x, meterMax.y - meterSize.y * fill };
                pDrawList->AddRectFilled( fillMin, meterMax, EditorColorUtil::toImU32( Internal::getMeterColor( heldDb ) ) );
            }
            pDrawList->AddRect( meterMin, meterMax, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Border" ) ) );

            const ImVec2 toggleSize = EditorChrome::measureTextExtent( EditorTextExtent::ofText( 4.0f, 0.0f ) );
            {
                const EditorStyleScope colors{
                    { ImGuiCol_Button, status._bMuted ? SW_THEME_COLOR( "Signal", "Error" ) : SW_THEME_COLOR( "Base", "ToggleInactive" ) }
                };
                if ( EditorWidgets::drawButton( EditorButtonDesc::sizedText( "M", EditorSize::measured( toggleSize ) ) ) )
                    _model.setBusMuted( busIndex, status._bMuted == false );
            }
            EditorAutomationMarks::recordFormat( "audiomixer.mute.%#", name );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "Mute" ) );
            ImGui::SameLine();
            {
                const EditorStyleScope colors{
                    { ImGuiCol_Button, status._bSolo ? SW_THEME_COLOR( "Signal", "Warning" ) : SW_THEME_COLOR( "Base", "ToggleInactive" ) }
                };
                if ( EditorWidgets::drawButton( EditorButtonDesc::sizedText( "S", EditorSize::measured( toggleSize ) ) ) )
                    _model.setBusSolo( busIndex, status._bSolo == false );
            }
            EditorAutomationMarks::recordFormat( "audiomixer.solo.%#", name );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "SoloOnlyThisBusItsAncestorsAnd" ) );
        }
    }

    void AudioMixerPanel::drawContent()
    {
        const AudioMixerStatus status = _model.refresh(); // 서비스 · 엔진은 ViewModel 이 찾는다 — 이 창은 값과 명령만 본다
        if ( status == AudioMixerStatus::ServiceStopped )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLabel", "TheAudioServiceIsNotRunning" ) );
            return;
        }
        if ( status == AudioMixerStatus::NoMixerGraph )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLabel", "NoMixerGraphHasBeenPublishedYet" ) );
            return;
        }

        drawPreviewBar();
        ImGui::Separator();
        const EditorChildScope childScope = EditorWidgets::beginChild( "##AudioMixerStrips", EditorSize::inherit(), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar );
        const uint32           busCount   = static_cast<uint32>( _model.getBusStatuses().size() );
        for ( uint32 busIndex = 0; busIndex < busCount; ++busIndex )
        {
            {
                const EditorIDScope idScope( static_cast<int32>( busIndex ) );
                drawBusStrip( busIndex );
            }
            constexpr EditorPx kStripSpacing{ 18.0f };
            ImGui::SameLine( 0.0f, kStripSpacing.toScreen() );
        }
    }

    SW_EDITOR_PANEL( AudioMixerPanel, AudioMixerPanel::kPanelID, EditorPanelCategory::Tool, 2100 );
    SW_EDITOR_PANEL_OPEN_COMMAND( AudioMixerOpen, "window.audioMixer", AudioMixerPanel );

    SW_AUTOMATION_WATCH( editorAudioMixerBusCount, "Editor.AudioMixerBusCount", "Mixer buses the Audio Mixer window lists", &AudioMixerPanelInternal::readBusCount, Simulation );
    SW_AUTOMATION_WATCH( editorAudioMixerMutedCount, "Editor.AudioMixerMutedCount", "Mixer buses that are muted", &AudioMixerPanelInternal::readMutedCount, Simulation );
    SW_AUTOMATION_WATCH( editorAudioMixerSoloCount, "Editor.AudioMixerSoloCount", "Mixer buses that are solo", &AudioMixerPanelInternal::readSoloCount, Simulation );
    SW_AUTOMATION_WATCH( editorAudioMixerBusVolume, "Editor.AudioMixerBusVolume", "User volume of the bus named by gv_editorWatchBus (-1 when there is none)",
                         &AudioMixerPanelInternal::readBusVolume, Simulation );
} // namespace sw::editor
