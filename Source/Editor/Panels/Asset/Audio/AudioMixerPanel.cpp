/**
 * @file AudioMixerPanel.cpp
 * @brief 오디오 믹서 창입니다(Window > Audio Mixer). 버스마다 피크 미터, 볼륨 페이더, 음소거, 솔로를 보이고 고치며, 이벤트와 클립을 미리 듣습니다.
 * @details 버스 상태 · 피크 표시 값 · 감시 값 · 이벤트 목록은 `AudioMixerViewModel`(Model/, ImGui 없음)이 들고, 이 창은 그리기와 클립 경로 입력란만 든다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/Color.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Panels/Asset/Audio/Model/AudioMixerViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kEventComboColumns = 27.0f; ///< 글자 칸 수
        constexpr float32 kClipPathColumns   = 32.0f;
        constexpr float32 kToggleColumns     = 4.0f;
    } // namespace

    /**
     * @class AudioMixerPanel
     * @brief 언리얼 Audio Mixer · 유니티 Audio Mixer 창 · Wwise Mixer 에 해당합니다. 버스 하나가 세로 띠 하나입니다.
     * @details 값은 오디오 스레드가 블록마다 게시한 사본(`AudioEngine::getBusStatuses`)에서 읽는다. 고치는 일은 게임 스레드 명령(`setBusVolume` · `setBusMuted` · `setBusSolo`)이고
     *          다음 블록(약 5 ms)에 적용된다. 사용자 볼륨은 옵션 메뉴와 같은 값이라 에디터에서 올린 소리가 게임 옵션에도 그대로 보인다.
     *          미터는 피크(절댓값 최대)를 dB 로 보이고 천천히 내려간다. 믹서 그래프 데이터를 고치면 에셋 핫 리로드(`AssetHotReloadSubsystem` → 엔진 캐시 `AudioData`)가 다시 읽어 이 창이 따라간다.
     */
    class AudioMixerPanel final : public EditorPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 96.0f, 22.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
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

    public:
        // 감시 값(`SW_AUTOMATION_WATCH`)은 이름 공간 범위에서 이 함수의 주소를 잡는다.
        /** @brief 지난 프레임에 게시된 감시 값 묶음(`AudioMixerViewModel::getWatchValues`)의 칸 @p TField 입니다. 창이 닫혀도 값이 있고, 패널이 없으면(첫 프레임 전) 값을 내지 않습니다. */
        template <auto TField>
        [[nodiscard]] static bool tryGetWatchValue( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
            const AudioMixerPanel* const                pPanel  = pPanels != nullptr ? pPanels->findPanel<AudioMixerPanel>() : nullptr;
            if ( pPanel == nullptr )
                return false;
            outValue = static_cast<float64>( pPanel->_model.getWatchValues().*TField );
            return true;
        }

        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "audiomixer";

        AudioMixerPanel();

        const utf8* getPanelTitle() const override { return "Audio Mixer"; }

    protected:
        void drawContent() override;

    private:
        void drawPreviewBar();
        void drawBusStrip( uint32 busIndex );

    private:
        AudioMixerViewModel _model;
        string              _clipPath;
    };

    AudioMixerPanel::AudioMixerPanel()
        : EditorPanel( EditorPanelOpenState::Closed, kInitialSize )
        , _model{}
        , _clipPath{}
    {
    }

    void AudioMixerPanel::drawPreviewBar()
    {
        const vector<hashed_string>& listEventName = _model.getEventNames();

        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Event" ) );
        ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( kEventComboColumns );
        const utf8* pPreview = listEventName.empty() ? "(no event library loaded)" : listEventName[_model.getSelectedEvent()].c_str();
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##AudioMixerEvent", pPreview ) )
        {
            EditorVirtualList virtualList( static_cast<int32>( listEventName.size() ) ); // 모든 라이브러리의 이벤트라 길이가 묶이지 않는다
            while ( virtualList.step() )
            {
                for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                {
                    const uint32 index = static_cast<uint32>( rowIndex );
                    if ( EditorWidgets::drawSelectable( { listEventName[index].c_str(), index == _model.getSelectedEvent() } ) )
                        _model.selectEvent( index );
                }
            }
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( listEventName.empty() );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Play" ), SW_LOCKEY( "EdButton", "PostEvent" ), "Post Event" ) } ) )
                _model.postSelectedEvent();
            EditorAutomationTags::record( "audiomixer.postEvent" );
        }

        ImGui::SameLine();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Clip" ) );
        ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( kClipPathColumns );
        (void)EditorWidgets::drawAssetPathField( "##AudioMixerClip", _clipPath, "audio/sample.wav", ".wav,.ogg", "audiomixer.clipPath" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _clipPath.empty() );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Play" ), SW_LOCKEY( "EdButton", "PlayClip" ), "Play Clip" ) } ) )
                (void)_model.playClip( _clipPath.c_str() ); // 파일이 없으면 false 이고 엔진이 로그를 남긴다
            EditorAutomationTags::record( "audiomixer.playClip" );
        }
    }

    void AudioMixerPanel::drawBusStrip( uint32 busIndex )
    {
        const AudioBusStatus& status = _model.getBusStatuses()[busIndex];
        const utf8*           pName  = status._name.c_str(); // 사본을 짓지 않는다 — 버스 이름은 `status` 가 쥔다

        const float32 heldDb = _model.getHeldPeakDecibel( busIndex );

        {
            const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
            // 띠는 앞 띠 옆(SameLine)에 놓여 그 줄의 글자 기준선(단추 높이)을 물려받는다 — 첫 띠만 기준선이 없어 6px 위에 그려졌다(ui_audit 26). 모든 띠를 단추 기준선에 맞춘다.
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted( pName );
            if ( heldDb < AudioMixerViewModel::kMeterFloorDb )
                ImGui::TextDisabled( "-inf dB" );
            else
                ImGui::Text( "%.1f dB", static_cast<float64>( heldDb ) );

            float32 volume = status._userVolume;
            if ( EditorWidgets::vSliderFloat( SW_WIDGET_ID( "##Volume" ), EditorSize::px( kStripWidth, kStripHeight ), &volume, 0.0f, 1.0f, "" ) )
                _model.setBusVolume( busIndex, volume );
            EditorAutomationTags::recordFormat( "audiomixer.volume.%#", pName );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "UserVolumeTheOptionsMenuValueCtrl" ) );

            ImGui::SameLine();
            const ImVec2 meterMin  = ImGui::GetCursorScreenPos();
            const ImVec2 meterSize = ImVec2{ kMeterWidth.toScreen(), kStripHeight.toScreen() };
            EditorWidgets::dummy( EditorSize::measured( meterSize ) );
            ImDrawList*  pDrawList = ImGui::GetWindowDrawList();
            const ImVec2 meterMax{ meterMin.x + meterSize.x, meterMin.y + meterSize.y };
            pDrawList->AddRectFilled( meterMin, meterMax, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "FrameBg" ) ) );
            const float32 fill = AudioMixerViewModel::computeMeterFill( heldDb );
            if ( fill > 0.0f )
            {
                const ImVec2 fillMin{ meterMin.x, meterMax.y - meterSize.y * fill };
                pDrawList->AddRectFilled( fillMin, meterMax, EditorColorUtil::toImU32( getMeterColor( heldDb ) ) );
            }
            pDrawList->AddRect( meterMin, meterMax, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Border" ) ) );

            const ImVec2 toggleSize = EditorChrome::measureTextExtent( EditorTextExtent::ofText( kToggleColumns, 0.0f ) );
            {
                const ScopedEditorStyle colors{
                    { ImGuiCol_Button, status._bMuted ? SW_THEME_COLOR( "Signal", "Error" ) : SW_THEME_COLOR( "Base", "ToggleInactive" ) }
                };
                if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( "M", EditorSize::measured( toggleSize ) ) ) )
                    _model.setBusMuted( busIndex, status._bMuted == false );
            }
            EditorAutomationTags::recordFormat( "audiomixer.mute.%#", pName );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "Mute" ) );
            ImGui::SameLine();
            {
                const ScopedEditorStyle colors{
                    { ImGuiCol_Button, status._bSolo ? SW_THEME_COLOR( "Signal", "Warning" ) : SW_THEME_COLOR( "Base", "ToggleInactive" ) }
                };
                if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( "S", EditorSize::measured( toggleSize ) ) ) )
                    _model.setBusSolo( busIndex, status._bSolo == false );
            }
            EditorAutomationTags::recordFormat( "audiomixer.solo.%#", pName );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "SoloOnlyThisBusItsAncestorsAnd" ) );
        }
    }

    void AudioMixerPanel::drawContent()
    {
        const AudioMixerStatus status = _model.refresh(); // 서비스 · 엔진은 ViewModel 이 찾는다 — 이 창은 값과 명령만 본다
        if ( status == AudioMixerStatus::ServiceStopped )
        {
            drawEmptyState( SW_LOCKEY( "EdLabel", "TheAudioServiceIsNotRunning" ) );
            return;
        }
        if ( status == AudioMixerStatus::NoMixerGraph )
        {
            drawEmptyState( SW_LOCKEY( "EdLabel", "NoMixerGraphHasBeenPublishedYet" ) );
            return;
        }

        drawPreviewBar();
        ImGui::Separator();
        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##AudioMixerStrips", EditorSize::inherit(), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar );
        const uint32            busCount   = static_cast<uint32>( _model.getBusStatuses().size() );
        for ( uint32 busIndex = 0; busIndex < busCount; ++busIndex )
        {
            {
                const ScopedEditorID idScope( static_cast<int32>( busIndex ) );
                drawBusStrip( busIndex );
            }
            constexpr EditorPx kStripSpacing{ 18.0f };
            ImGui::SameLine( 0.0f, kStripSpacing.toScreen() );
        }
    }

    SW_EDITOR_PANEL( AudioMixerPanel, AudioMixerPanel::kPanelID, EditorPanelCategory::Tool, AudioMixer );
    SW_EDITOR_REGISTER( EditorCommandRegistration, AudioMixerOpen,
                        EditorCommandRegistration::makeWindowCommand<&EditorPanelCollectionSubsystem::runOpenCommand<AudioMixerPanel>>(
                            "window.audioMixer", "Audio Mixer", "Opens the audio mixer window (bus meters, mute, solo, volume)",
                            EditorCommandInfo( "Audio", SW_EDITOR_ICON_NAME( "Settings" ) ).inMenu( EditorMenuType::Window, 2230 ) ) );

    SW_AUTOMATION_WATCH( editorAudioMixerBusCount, "Editor.AudioMixerBusCount", "Mixer buses the Audio Mixer window lists",
                         &AudioMixerPanel::tryGetWatchValue<&AudioMixerViewModel::WatchValues::_busCount>, Simulation );
    SW_AUTOMATION_WATCH( editorAudioMixerMutedCount, "Editor.AudioMixerMutedCount", "Mixer buses that are muted",
                         &AudioMixerPanel::tryGetWatchValue<&AudioMixerViewModel::WatchValues::_mutedCount>, Simulation );
    SW_AUTOMATION_WATCH( editorAudioMixerSoloCount, "Editor.AudioMixerSoloCount", "Mixer buses that are solo",
                         &AudioMixerPanel::tryGetWatchValue<&AudioMixerViewModel::WatchValues::_soloCount>, Simulation );
    SW_AUTOMATION_WATCH( editorAudioMixerBusVolume, "Editor.AudioMixerBusVolume", "User volume of the bus named by gv_editorWatchBus (-1 when there is none)",
                         &AudioMixerPanel::tryGetWatchValue<&AudioMixerViewModel::WatchValues::_watchedBusVolume>, Simulation );
} // namespace sw::editor
