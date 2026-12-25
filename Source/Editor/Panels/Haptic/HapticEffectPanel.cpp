/**
 * @file HapticEffectPanel.cpp
 * @brief 진동 효과 창입니다. 진동 효과(`*.haptic.xml`)의 키를 고치고, 두 모터의 곡선을 보며, 저장하기 전에 패드로 재생해 봅니다.
 * @details 언리얼 Force Feedback Effect 편집기 자리다. 문서 · 되돌리기 · 저장 · 검증과 칸 그리기는 틀(`CatalogDomainPanel`)이, 키의 명령과 곡선 표본은 `HapticEffectEditModel`,
 *          재생은 `HapticPreviewModel`(둘 다 Model/, ImGui 없음)이 든다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Catalog/CatalogDomainPanel.h"
#include "Editor/Panels/Haptic/Model/HapticEffectEditModel.h"
#include "Editor/Panels/Haptic/Model/HapticPreviewModel.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class HapticEffectPanel
     * @brief 파일 머리말 참고.
     */
    class HapticEffectPanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorPanelSize kInitialSize  = EditorPanelSize::ofText( 120.0f, 34.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32         kListColumns  = 34.0f;                                    ///< 키 목록의 처음 폭(글자 칸 수)
        static constexpr float32         kCurveLines   = 5.0f;                                     ///< 모터 하나의 곡선 높이(글자 줄 수)
        static constexpr uint32          kCurveSamples = 128;                                      ///< 곡선 하나의 표본 수

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "haptic_effect";

        HapticEffectPanel();

        void        shutdown() override { _preview.stop(); }
        const utf8* getPanelTitle() const override { return "Haptic Effect"; }

        /** @brief 연 효과의 키 수입니다(감시 값 `Editor.HapticKeyCount`). */
        uint32 getKeyCount() const { return static_cast<uint32>( _model.getKeyElements().size() ); }
        /** @brief 고른 키의 저주파 모터 세기입니다(감시 값 `Editor.HapticKeyLow`). 고르지 않았으면 false 입니다. */
        [[nodiscard]] bool tryGetSelectedLow( float32& outValue ) const;
        /** @brief 재생하고 있으면 1 입니다(감시 값 `Editor.HapticPlaying`). */
        uint32 getPlayingCount() const { return _preview.isPlaying() ? 1 : 0; }

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override;
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdHaptic", "NoFileHint" ); }
        // 보이지 않는 창이 패드를 계속 울리지 않는다
        void onPanelCollapsed() override { _preview.stop(); }
        void onPanelClosed() override { _preview.stop(); }

    private:
        void drawPlayback();
        /** @brief 모터 하나의 곡선과 재생 자리입니다. */
        void drawCurve( const utf8* pLabel, const vector<float32>& listStrength );
        void drawSelectedKey();

    private:
        HapticEffectEditModel _model;
        HapticPreviewModel    _preview;
        vector<float32>       _listLow;  ///< 그리는 저주파 곡선 표본(그릴 때마다 채운다 — 저장 공간을 다시 쓴다)
        vector<float32>       _listHigh; ///< 그리는 고주파 곡선 표본
        uint32                _selectedKey;
    };

    SW_EDITOR_PANEL( HapticEffectPanel, HapticEffectPanel::kPanelID, EditorPanelCategory::Tool, HapticEffect );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorHapticKeyCount, "Editor.HapticKeyCount", "Keys of the effect open in the Haptic Effect window", HapticEffectPanel, &HapticEffectPanel::getKeyCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorHapticKeyLow, "Editor.HapticKeyLow", "Low-frequency motor strength of the key selected in the Haptic Effect window", HapticEffectPanel,
                                   &HapticEffectPanel::tryGetSelectedLow, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorHapticPlaying, "Editor.HapticPlaying", "1 while the Haptic Effect window plays the edited effect", HapticEffectPanel, &HapticEffectPanel::getPlayingCount,
                                   Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorHapticValidation, "Editor.HapticValidation", "CatalogValidationState name of the last game-loader check of the Haptic Effect window", HapticEffectPanel,
                                   &HapticEffectPanel::getValidationState, Simulation );

    HapticEffectPanel::HapticEffectPanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "haptic", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _preview{}
        , _listLow{}
        , _listHigh{}
        , _selectedKey{ 0 }
    {
    }

    bool HapticEffectPanel::tryGetSelectedLow( float32& outValue ) const
    {
        if ( _selectedKey >= getKeyCount() )
            return false;
        outValue = _model.getEffect()._listKey[_selectedKey]._low;
        return true;
    }

    void HapticEffectPanel::onDomainDocumentLoaded()
    {
        _preview.stop();
        _selectedKey = 0;
    }

    void HapticEffectPanel::drawCatalogList()
    {
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##hapticKeys", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            StringBuilder<constant::buffer::kMax64> label;
            for ( uint32 key = 0; key < getKeyCount(); ++key )
            {
                const ScopedEditorID keyID( static_cast<int32>( key ) );
                const HapticKeyDef&  def = _model.getEffect()._listKey[key];
                label.clear();
                label.appendFormat( "%# s   %# / %#", Fmt( def._time, Format().precision( 3 ) ), Fmt( def._low, Format().precision( 2 ) ), Fmt( def._high, Format().precision( 2 ) ) );
                if ( EditorWidgets::drawSelectable( { label.c_str(), _selectedKey == key } ) )
                    _selectedKey = key;
                EditorAutomationTags::recordFormat( "haptic.item.%#", key ); // 시나리오가 키를 고른다(editor/haptic_effect_edit)
            }
        }
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _selectedKey >= getKeyCount() );
        const bool               bAdd          = EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdHaptic", "AddKey" ) } );
        EditorAutomationTags::record( "haptic.addKey" );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdHaptic", "RemoveKey" ) } );
        EditorAutomationTags::record( "haptic.removeKey" );
        if ( bAdd )
        {
            const bool bAdded = _model.addKey( _selectedKey );
            reportEdit( bAdded );
            if ( bAdded )
                ++_selectedKey;
        }
        else if ( bRemove )
        {
            const bool bRemoved = _model.removeKey( _selectedKey );
            reportEdit( bRemoved );
            if ( bRemoved && _selectedKey > 0 )
                --_selectedKey;
        }
    }

    void HapticEffectPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        if ( _preview.isPlaying() )
        {
            _preview.advance( ImGui::GetIO().DeltaTime );
            requestAnimationFrame(); // 재생하는 동안 에디터 유휴로 들지 않는다
        }
        drawPlayback();
        _model.collectCurves( kCurveSamples, _listLow, _listHigh );
        drawCurve( SW_LOCKEY( "EdHaptic", "LowMotor" ), _listLow );
        drawCurve( SW_LOCKEY( "EdHaptic", "HighMotor" ), _listHigh );
        drawFieldRows( "effect", _model.getDocument().getParsed().getRootIndex(), *HapticEffectDef::StaticType(), &_model.getEffect() );
        drawSelectedKey();
    }

    void HapticEffectPanel::drawPlayback()
    {
        const bool bPlay = EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdHaptic", "Play" ) } );
        EditorAutomationTags::record( "haptic.play" );
        const bool bStop = EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdHaptic", "Stop" ) } );
        EditorAutomationTags::record( "haptic.stop" );
        ImGui::SameLine();
        ImGui::Text( "%.3f s", _model.getEffect().getDuration().toSeconds() );
        if ( bPlay )
            _preview.play( _model.getEffect() );
        else if ( bStop )
            _preview.stop();
    }

    void HapticEffectPanel::drawCurve( const utf8* pLabel, const vector<float32>& listStrength )
    {
        const ScopedEditorID curveID( pLabel );
        ImGui::TextUnformatted( pLabel );
        EditorWidgets::plotLines( "##hapticCurve", listStrength.data(), static_cast<int32>( listStrength.size() ), 0, nullptr, 0.0f, 1.0f,
                                  EditorSize{ EditorWidth::fill(), EditorHeight::lines( kCurveLines ) } );
        if ( _preview.isPlaying() == false )
            return;
        const ImVec2  plotMin = ImGui::GetItemRectMin();
        const ImVec2  plotMax = ImGui::GetItemRectMax();
        const float32 timeX   = plotMin.x + ( plotMax.x - plotMin.x ) * _preview.computeCurveRatio();
        ImGui::GetWindowDrawList()->AddLine( ImVec2( timeX, plotMin.y ), ImVec2( timeX, plotMax.y ), ImGui::GetColorU32( ImGuiCol_CheckMark ) );
    }

    void HapticEffectPanel::drawSelectedKey()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdHaptic", "Key" ) );
        if ( _selectedKey >= getKeyCount() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdHaptic", "PickKeyHint" ) );
            return;
        }
        drawFieldRows( "key", _model.getKeyElements()[_selectedKey], *HapticKeyDef::StaticType(), &_model.getEffect()._listKey[_selectedKey] );
    }
} // namespace sw::editor
