/**
 * @file CameraPresetPanel.cpp
 * @brief 카메라 프리셋 파일(`*.cameras.xml`)의 프리셋을 미리보기 씬에서 보고 시점 칸을 고치는 창입니다(Cinemachine 가상 카메라의 인스펙터와 Scene 뷰, 언리얼 카메라 리그 미리보기에 해당).
 * @details 프리셋 파일 · 고름 · 대상 요 · 시점 칸 편집 · 카메라 자리 풀기는 `CameraPresetViewModel`(Model/, ImGui 없음)이 들고, 이 창은 그리기와 미리보기 씬 · 뷰포트만 쥔다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Game/Framework/Plugin/Editor/CameraPresets/Model/CameraPresetViewModel.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw
{
    // 에디터 확장 CameraPresets 의 글(에디터 현지화 폴더의 `plugins/camera_presets/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 배포 팩에 담지 않는다.
    SW_STATIC_REGISTRATION( LocalizationModuleProject, EditorPluginCameraPresetsText, "editor/localization/plugins/camera_presets/camera_presets.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    namespace
    {
        constexpr float32 kMaxTargetYawDegrees = 180.0f; ///< 대상 요 슬라이더의 범위(±, 도)
    } // namespace

    /**
     * @class CameraPresetPanel
     * @brief 연 프리셋 파일의 프리셋 하나를 골라, 미리보기 씬의 대상(원점 위 캡슐)에 대해 그 프리셋이 놓는 카메라를 자유 카메라로 보이고 시점 칸(거리 · 피벗 높이 · 피치 · 요)을 고칩니다.
     * @details 프리셋은 `CameraModeState::evaluatePreset`(상태 없는 순수 계산)으로 푼다. 입력 · 암 · 프레이밍 · 흔들림 상태는 없어 Orbit 은 프리셋의 요 · 피치 그대로,
     *          Follow · FirstPerson · ThirdPerson 은 "대상 요" 슬라이더가 정한 방향의 대상에서 본 자리다. 직교 프리셋은 뷰포트가 원근만 그려 시야각으로 대신 보인다.
     *          뷰포트 카메라는 프리셋을 고르거나 시점 칸 · 대상 요를 바꿀 때만 놓는다 — 그 뒤 끌기 · 휠은 자유 카메라로 둘러본다.
     *          시점 칸은 Enter 로 확정하고, 편집은 이 창의 문서 스택에 올라 Ctrl+Z · 저장 · 닫기 확인이 다른 문서 창과 같다. 저장하면 런타임 로더로 검증한다(카탈로그 창과 같은 판정).
     *          그 밖의 섹션(렌즈 · 감쇠 · 블렌드 …)은 카탈로그 편집기가 고친다.
     */
    class CameraPresetPanel : public EditorPreviewPanel
    {
    private:
        /// @brief 프리셋 목록의 높이(줄 수)입니다.
        static constexpr float32 kListRowCount = 6.0f;
        /// @brief 시점 수 칸이 보이는 소수 자리입니다(칸의 `%.3f`).
        static constexpr int32 kViewDecimalCount = 3;

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "camerapreset_preview";

        CameraPresetPanel();

        const utf8* getPanelTitle() const override { return "Camera Presets"; }

        /** @brief 지금 고른 프리셋 번호입니다(감시 값 `Editor.CameraPresetSelected`). 없으면 -1 입니다. */
        int32 getSelectedIndex() const { return _model.getSelectedIndex(); }
        /** @brief 문서의 프리셋 수입니다. */
        uint32 getPresetCount() const { return _model.getPresetCount(); }
        /** @brief 마지막 저장 뒤 런타임 로더 검증의 결과입니다(감시 값 `Editor.CameraPresetValidation`). */
        CatalogValidationState getValidationState() const { return _model.getSession().getValidationState(); }
        /** @brief 미리보기 카메라의 눈 높이(월드 Y)입니다(감시 값 `Editor.CameraPresetEyeHeight`). 아직 프리셋 자리에 놓지 않았으면 false 입니다. */
        [[nodiscard]] bool tryGetEyeHeight( float32& outValue ) const;
        /** @brief 대상의 세로축에서 미리보기 카메라 눈까지의 수평 거리입니다(감시 값 `Editor.CameraPresetEyeRange`). 아직 프리셋 자리에 놓지 않았으면 false 입니다. */
        [[nodiscard]] bool tryGetEyeRange( float32& outValue ) const;

    protected:
        void drawDocumentContent() override;

        /** @brief 문서 글을 쓰고 런타임 로더로 검증합니다(`CatalogFileSession::saveDocument` — 카탈로그 창과 같은 쓰기 차례). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        bool               canAcceptDocumentPath( string_view assetPath ) const override;

        /** @brief 미리보기 씬에 대상(캡슐) 하나를 스폰합니다. */
        void populatePreviewScene( Scene& scene ) override;

    private:
        ReadResult loadDocument( string_view path ) override;
        /** @brief 모델이 카메라 자리를 내면 뷰포트 카메라를 그 자리에 놓습니다. */
        void applySelectedPresetToViewport();
        /** @brief 고른 프리셋의 시점 수 칸(거리 · 피치 · 요 · 피벗 높이)입니다. Enter 로 확정한다 — 치는 동안의 값(빈 칸)을 로더에 넘기지 않는다. */
        void drawViewValues( const CameraPresetDef& preset );
        /** @brief 프리셋 자리에 놓인 미리보기 카메라의 눈 자리입니다. 씬이 없거나 아직 놓지 않았으면 false 입니다. */
        [[nodiscard]] bool tryGetEye( float3& outEye ) const;

    private:
        CameraPresetViewModel _model;
    };

    SW_EDITOR_PANEL( CameraPresetPanel, CameraPresetPanel::kPanelID, EditorPanelCategory::Tool, AnimationClipPreview );
    SW_AUTOMATION_PANEL_WATCH( editorCameraPresetCount, "Editor.CameraPresetCount", "Presets in the file the Camera Presets panel has open (fails while the panel is closed)",
                               CameraPresetPanel, &CameraPresetPanel::getPresetCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorCameraPresetSelected, "Editor.CameraPresetSelected", "Index of the preset selected in the Camera Presets panel (-1 = none, fails while the panel is closed)",
                               CameraPresetPanel, &CameraPresetPanel::getSelectedIndex, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorCameraPresetEyeHeight, "Editor.CameraPresetEyeHeight", "World Y of the preview camera the Camera Presets panel placed for the selected preset", CameraPresetPanel,
                               &CameraPresetPanel::tryGetEyeHeight, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorCameraPresetEyeRange, "Editor.CameraPresetEyeRange", "Horizontal distance from the preview target to the camera the Camera Presets panel placed",
                               CameraPresetPanel, &CameraPresetPanel::tryGetEyeRange, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorCameraPresetValidation, "Editor.CameraPresetValidation", "CatalogValidationState name of the last game-loader check of the Camera Presets panel",
                               CameraPresetPanel, &CameraPresetPanel::getValidationState, Simulation );

    CameraPresetPanel::CameraPresetPanel()
        : EditorPreviewPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus }
        , _model{ getDocumentCommandStack(), SW_DELEGATE_FUNCTION( CatalogDocument::InteractionDelegate, &EditorWidgets::getEditInteraction ) } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
    {
    }

    bool CameraPresetPanel::tryGetEye( float3& outEye ) const
    {
        if ( getPreviewScene() == nullptr || getPreviewViewport().isFreeCamera() == false )
            return false;
        float4x4 viewProjection{};
        getPreviewViewport().computeViewProjection( 1.0f, viewProjection, outEye ); // 눈 자리는 화면 비율과 무관하다
        return true;
    }

    bool CameraPresetPanel::tryGetEyeHeight( float32& outValue ) const
    {
        float3 eye{};
        if ( tryGetEye( eye ) == false )
            return false;
        outValue = eye._y;
        return true;
    }

    bool CameraPresetPanel::tryGetEyeRange( float32& outValue ) const
    {
        float3 eye{};
        if ( tryGetEye( eye ) == false )
            return false;
        outValue = MathUtil::sqrt( eye._x * eye._x + eye._z * eye._z ); // 미리보기 대상은 원점 위에 선다
        return true;
    }

    void CameraPresetPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        _model.editSession().editDocument().flushEdit(); // 끝난 편집 구간을 한 단계로 올린다(다른 카탈로그 창은 기반이 부른다)
        beginPreviewFrame();
        drawDocumentOpenBar( "camerapreset" );

        if ( getLoadedAssetPath().empty() )
        {
            drawEmptyState( SW_LOCKEY( "EdPlugin", "CameraPresetNoFileHint" ) );
            return;
        }

        ImGui::TextDisabled( "%s", getLoadedAssetPath().c_str() );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "camerapreset", nullptr );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "camerapreset", SW_LOCKEY( "EdPluginTip", "CameraPresetReload" ) );
        drawUndoRedoButtons( "camerapreset", true ); // 행 다시 짓기는 문서의 적용 콜백이 한다(모델 생성자)

        // 프리셋 목록 — 고르면 뷰포트 카메라가 그 프리셋이 놓는 자리로 간다.
        const float32 listHeight = ImGui::GetTextLineHeightWithSpacing() * kListRowCount;
        if ( const EditorWidgets::ScopedMenu listBox = EditorWidgets::beginListBox( SW_WIDGET_ID( "##presets" ), EditorSize{ EditorWidth::fill(), EditorHeight::measured( listHeight ) } ) )
        {
            const CameraPresetCatalog& catalog = _model.getCatalog();
            for ( uint32 index = 0; index < _model.getPresetCount(); ++index )
            {
                const CameraPresetDef&                  preset    = catalog.getAt( index );
                const bool                              bSelected = static_cast<int32>( index ) == _model.getSelectedIndex();
                fixed_string<constant::buffer::kMax128> label;
                formatstring( label, "%#  [%#]", preset._id.c_str(), EnumNameCache::getEnumName( preset._view._mode ) );
                if ( EditorWidgets::drawSelectable( { label.c_str(), bSelected } ) )
                    _model.selectPreset( index );
                EditorAutomationTags::recordFormat( "camerapreset.row.%#", preset._id.c_str() ); // 시나리오가 행을 고른다(editor/camera_presets)
            }
        }

        const CameraPresetDef* pPreset = _model.findSelectedPreset();
        if ( pPreset != nullptr )
        {
            const CameraPresetDef& preset = *pPreset;
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdPluginFormat", "OffsetDistancePitchYaw", TextArgumentList().addDecimal( "offsetX", static_cast<float64>( preset._view._offset._x ), 2 ).addDecimal( "offsetY", static_cast<float64>( preset._view._offset._y ), 2 ).addDecimal( "offsetZ", static_cast<float64>( preset._view._offset._z ), 2 ).addDecimal( "distance", static_cast<float64>( preset._view._distance ), 2 ).addDecimal( "pitch", static_cast<float64>( preset._view._pitch.radians() ), 3 ).addDecimal( "yaw", static_cast<float64>( preset._view._yaw.radians() ), 3 ).addDecimal( "computeFieldOfViewY", static_cast<float64>( preset._lens.computeFieldOfViewY() ), 3 ) ).c_str() );
            if ( preset._lens._bOrthographic || preset._view._mode == CameraPresetMode::OrthoTopDown )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "OrthographicPresetThePreviewDrawsItInPerspective" ) );
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "TargetYaw" ) );
            ScopedEditorChrome resetGroup = EditorWidgets::beginResetToDefaultGroup();
            if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Targetyaw" ), &_model.getMutableTargetYawDegrees(), -kMaxTargetYawDegrees, kMaxTargetYawDegrees, "%.0f deg" ) )
                _model.markViewportDirty();
            bool       bHovered  = false;
            const bool bResetYaw = resetGroup.finishResetToDefaultGroup( _model.getMutableTargetYawDegrees() != CameraPresetViewModel::kDefaultTargetYawDegrees, bHovered ); // R10 — 휠클릭은 기본 요로
            if ( bResetYaw )
            {
                _model.getMutableTargetYawDegrees() = CameraPresetViewModel::kDefaultTargetYawDegrees;
                _model.markViewportDirty();
            }
            EditorAutomationTags::record( "camerapreset.targetYaw" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "DirectionTheTargetFacesFollowFirstPersonAnd" ) );
            drawViewValues( preset ); // 편집 명령이 카탈로그를 다시 읽어 `preset` 이 낡는다 — 이 뒤로는 읽지 않는다
        }

        applySelectedPresetToViewport();
        const float2 viewSize = computeViewportFillSize();
        drawPreviewViewport( viewSize, false ); // 기즈모가 없다
        EditorWidgets::drawPanelStatus( _model.getStatusText() );
    }

    void CameraPresetPanel::drawViewValues( const CameraPresetDef& preset )
    {
        /** @brief 시점 수 칸 하나(XML 칸 이름 · 지금 값 · 시나리오 표식)입니다. 이름표는 데이터 철자라 번역하지 않는다. */
        struct ViewNumber
        {
            string      _attribute{};
            float32     _value{ 0.0f };
            const utf8* _pMark{ nullptr };
        };
        const ViewNumber arrNumber[] = {
            {       XMLFields::getFieldAttributeName( &CameraViewDef::_distance ),        preset._view._distance,        "camerapreset.distance"},
            {          XMLFields::getFieldAttributeName( &CameraViewDef::_pitch ), preset._view._pitch.degrees(),           "camerapreset.pitch"},
            {            XMLFields::getFieldAttributeName( &CameraViewDef::_yaw ),   preset._view._yaw.degrees(),             "camerapreset.yaw"},
            {XMLFields::getFieldAttributeName( &CameraViewDef::_referenceHeight ), preset._view._referenceHeight, "camerapreset.referenceHeight"},
        };
        for ( const ViewNumber& number : arrNumber )
        {
            const ScopedEditorID idScope( number._attribute.c_str() );
            float32              value = number._value;
            EditorWidgets::drawPropertyRowLabel( number._attribute.c_str() );
            const bool bEntered = EditorWidgets::inputFloat( SW_WIDGET_ID( "##viewNumber" ), &value, 0.0f, 0.0f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue );
            EditorAutomationTags::record( number._pMark );
            if ( bEntered && CameraPresetViewModel::isNewEntry( value, number._value, kViewDecimalCount ) )
            {
                _model.editSession().reportEdit( _model.setViewNumber( number._attribute, value ) );
                return; // 명령이 카탈로그를 다시 읽어 `preset` 이 낡았다 — 남은 칸은 다음 프레임에 그린다
            }
        }
        const float32 height  = preset._view._offset._y;
        float32       entered = height;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "PivotHeight" ) );
        const bool bHeightEntered = EditorWidgets::inputFloat( SW_WIDGET_ID( "##viewHeight" ), &entered, 0.0f, 0.0f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue );
        EditorAutomationTags::record( "camerapreset.height" );
        if ( bHeightEntered && CameraPresetViewModel::isNewEntry( entered, height, kViewDecimalCount ) )
            _model.editSession().reportEdit( _model.setViewHeight( entered ) );
    }

    bool CameraPresetPanel::saveDocument( AssetWriter& writer )
    {
        return _model.editSession().saveDocument( writer, getDocumentDiskPath(), getLoadedAssetPath() );
    }

    bool CameraPresetPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, _model.getType() );
    }

    ReadResult CameraPresetPanel::loadDocument( string_view path )
    {
        // 읽지 못하면 저장을 막는다(`Invalid`). 열린 문서 · 고름은 앞 문서 그대로다.
        const ReadResult result = loadModelDocument( _model, path );
        if ( result == ReadResult::Read )
            _model.selectPreset( 0 ); // 새 문서는 첫 프리셋부터 본다
        return result;
    }

    void CameraPresetPanel::populatePreviewScene( Scene& scene )
    {
        _model.populateScene( scene );
    }

    void CameraPresetPanel::applySelectedPresetToViewport()
    {
        // 씬이 아직 없으면 놓지 않는다 — 모델은 놓아야 함을 그대로 들고 다음 그리기에서 다시 낸다.
        CameraPresetViewModel::ViewportPose pose{};
        if ( getPreviewScene() == nullptr || _model.takeViewportPose( getPreviewViewport().getImageSize(), pose ) == false )
            return;
        getPreviewViewport().setFreeCamera( pose._position, pose._yaw, pose._pitch, pose._fieldOfViewY );
    }
} // namespace sw::editor
