/**
 * @file DestructionPreviewPanel.cpp
 * @brief 파괴 미리보기 창 — 파괴 재질 프로필(`*.destruction.xml`)을 열어 값을 고치고, 미리보기 씬에 놓은 파괴 대상(메시 + 곁 `.fracture`)에 충격을 주어 조각이 어떻게 떨어지는지 봅니다.
 * @details 언리얼 Fracture 모드 · Geometry Collection 에디터에서 피해 임계값을 고치고 뷰포트에서 부숴 보는 자리다. 프로필 읽기 · 편집 · 대상 놓기 · 충격은
 *          `DestructionPreviewViewModel`(Model/, ImGui 없음)이 하고, 이 창은 그리기와 미리보기 씬 · 뷰포트만 쥔다(MVVM 계약).
 *          고친 값은 저장한 뒤 다시 놓은 대상에 듣는다(대상은 디스크의 프로필을 읽는다 — 래그돌 미리보기와 같다).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Panels/Asset/Physics/Model/DestructionPreviewViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/PropertyGrid/EditorPropertyGrid.h"
#include "Editor/Viewport/EditorProjectedLineRenderer.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class DestructionPreviewPanel
     * @brief 연 파괴 프로필을 속성 격자로 고치고, 고른 메시를 미리보기 씬에 파괴 대상(`FractureComponent`)으로 놓아 충격을 줍니다.
     * @details 대상은 프로필이 아니라 메시 + 곁의 `.fracture` 다 — 프로필은 형태를 모르므로 부술 메시를 사람이 고른다(래그돌 미리보기가 입힐 몸을 고르는 것과 같다).
     *          미리보기 정책은 틱 + 물리 + 플레이다(`getPreviewPolicy`) — 파괴 컴포넌트는 물리 프레임에서 상태를 시작하고 조각 바디를 세운다.
     */
    class DestructionPreviewPanel : public EditorPreviewPanel
    {
    private:
        /// @brief 대상을 중심으로 화면에 담을 높이 · 반지름(미터)입니다 — 상자 · 벽 한 장과 흩어진 조각이 들어간다.
        static constexpr float32 kFrameCenterHeight = 1.0f;
        static constexpr float32 kFrameRadius       = 3.5f;
        /// @brief 편집 칸의 폭(글자 수)입니다. 창 폭이 이 두 배보다 좁으면 편집 칸이 뷰포트 아래로 내려간다.
        static constexpr float32 kEditorColumns = 48.0f;
        /// @brief 충격 슬라이더의 위쪽 끝입니다 — 변형(프로필 임계값의 몇 배) · 반경(m) · 충격량(N*s).
        static constexpr float32 kMaxImpactStrain  = 1000.0f;
        static constexpr float32 kMaxImpactRadius  = 5.0f;
        static constexpr float32 kMaxImpactImpulse = 500.0f;
        /// @brief 임계값 칸을 끌 때 픽셀당 바뀌는 값과 아래 · 위쪽 끝입니다(0 이하는 프로필 읽기가 받지 않는다).
        static constexpr float32 kThresholdDragSpeed = 1.0f;
        static constexpr float32 kMinThreshold       = 0.1f;
        static constexpr float32 kMaxThreshold       = 100000.0f;
        /// @brief 임계값 칸의 폭(글자 수)입니다.
        static constexpr float32 kThresholdColumns = 10.0f;

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "destruction_preview";

        DestructionPreviewPanel();

        const utf8* getPanelTitle() const override { return "Destruction Preview"; }

        /** @brief 미리보기 대상이 읽은 파쇄 에셋의 조각 수입니다. 대상이 없거나 파쇄 에셋을 아직 읽지 못했으면 false 입니다(감시 값 `Editor.DestructionPreviewPieces`). */
        [[nodiscard]] bool tryGetPieceCount( uint32& outCount ) const;
        /** @brief 미리보기 대상에서 떨어진 조각 수입니다(쪼개지기 전에는 0). 대상이 없으면 false 입니다(감시 값 `Editor.DestructionPreviewDetachedPieces`). */
        [[nodiscard]] bool tryGetDetachedPieceCount( uint32& outCount ) const;
        /** @brief 연 프로필의 깊이별 변형 임계값 수입니다(감시 값 `Editor.DestructionPreviewThresholds` — 편집 · 되돌리기를 시나리오가 본다). 읽은 문서가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetThresholdCount( uint32& outCount ) const;
        /** @brief 켠 겹쳐 그리기가 내는 선분 수입니다(조각마다 모서리 12 + 끊기지 않은 연결마다 1). 대상이 파쇄 에셋을 읽기 전에는 false 입니다(감시 값 `Editor.DestructionPreviewOverlayLines`). */
        [[nodiscard]] bool tryGetOverlayLineCount( uint32& outCount ) const;

    protected:
        /** @brief 틱 + 물리 + 플레이 — 파괴 컴포넌트의 `onBeginPlay` 와 물리 프레임이 돌아야 조각이 선다. */
        ScenePreviewPolicy getPreviewPolicy() const override;
        /** @brief 바닥 면이 y = 0 이다(조각이 쌓이는 높이). */
        EditorPreviewEnvironment getPreviewEnvironment() const override;
        void                     drawDocumentContent() override;

        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        bool               canAcceptDocumentPath( string_view assetPath ) const override;
        string             captureDocumentText() const override { return _model.captureText(); }
        [[nodiscard]] bool applyDocumentText( string_view text ) override { return _model.applyText( text ); }

        /** @brief 정적 바닥 바디를 세운다. 대상은 "Spawn" 을 누르면 놓는다. */
        void populatePreviewScene( Scene& scene ) override;
        /** @brief 맞춤(F)과 창을 처음 열 때의 카메라가 담을 구입니다. */
        bool tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override;

    private:
        ToolAssetLoadResult loadDocument( string_view path ) override;
        /** @brief 대상 줄(메시 경로 · Spawn · 앵커)과 충격 줄(Impact · Reset · 변형 · 반경 · 충격량), 조각 수 줄을 그립니다. */
        void drawPreviewControls();
        /** @brief 프로필 편집 칸 — 절마다 속성 격자, 깊이별 변형 임계값 목록. */
        void drawProfileEditor();
        /** @brief 절 하나를 속성 격자로 그립니다. 고치면 @p onEdited 가 그 절을 원문에 쓴다. */
        void drawSection( DestructionProfileSection section, const utf8* pTitle, Delegate<void( const PropertyInfo& )> onEdited );
        /** @brief 깊이별 변형 임계값을 끌어 고치는 칸과 깊이 더하기 · 빼기 단추입니다. */
        void drawStrainThresholdList();
        /** @brief 다시 쪼개기 줄(조각 수 · 시드 · Fracture again)입니다 — 파쇄 에셋이 아직 없는 메시도 여기서 처음 쪼갠다. */
        void drawFractureControls();
        /** @brief 모델이 모은 조각 상자 · 연결 선을 미리보기 이미지 위에 그립니다(래그돌 미리보기의 겹쳐 그리기와 같은 선 그리기). */
        void drawOverlay();

    private:
        DestructionPreviewViewModel    _model;
        DestructionPreviewState        _previewState;    ///< 프레임마다 다시 채운다(값만)
        EditorPropertyGrid             _grid;            ///< 절마다 대상을 바꿔 그린다
        vector<hashed_string>          _listNoDrawnName; ///< 격자에 넘기는 "이미 그린 이름" — 늘 비어 있다
        vector<DestructionPreviewLine> _listOverlayLine; ///< 겹쳐 그릴 선분(그릴 때마다 채운다 — 저장 공간을 다시 쓴다)
    };

    SW_EDITOR_PANEL( DestructionPreviewPanel, DestructionPreviewPanel::kPanelID, EditorPanelCategory::Tool, DestructionPreview );
    SW_AUTOMATION_PANEL_WATCH( editorDestructionPreviewPieces, "Editor.DestructionPreviewPieces",
                               "Pieces of the fracture asset the Destruction Preview subject read (fails while the panel is closed, there is no subject or no fracture data yet)", DestructionPreviewPanel,
                               &DestructionPreviewPanel::tryGetPieceCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorDestructionPreviewDetachedPieces, "Editor.DestructionPreviewDetachedPieces",
                               "Pieces that came off the anchors of the Destruction Preview subject, 0 while it is intact (fails while there is no subject)", DestructionPreviewPanel,
                               &DestructionPreviewPanel::tryGetDetachedPieceCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorDestructionPreviewThresholds, "Editor.DestructionPreviewThresholds",
                               "Strain thresholds (one per depth) of the profile open in the Destruction Preview panel (fails while no profile is read)", DestructionPreviewPanel,
                               &DestructionPreviewPanel::tryGetThresholdCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorDestructionPreviewOverlayLines, "Editor.DestructionPreviewOverlayLines",
                               "Line segments the Destruction Preview draws over its subject: 12 per piece box and one per unbroken link, for the overlays that are on (fails while there is no fracture data)",
                               DestructionPreviewPanel, &DestructionPreviewPanel::tryGetOverlayLineCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorDestructionPreviewSceneFrames, "Editor.DestructionPreviewSceneFrames", "Frames the Destruction Preview panel asked the renderer to draw its preview scene",
                               DestructionPreviewPanel, &EditorPreviewPanel::getPreviewSceneFrameCount, Render );

    DestructionPreviewPanel::DestructionPreviewPanel()
        : EditorPreviewPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus }
        , _model{}
        , _previewState{}
        , _grid{}
        , _listNoDrawnName{}
        , _listOverlayLine{}
    {
        _model.setDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다
    }

    bool DestructionPreviewPanel::saveDocument( AssetWriter& writer )
    {
        return saveModelDocument( _model, writer ); // 까닭은 상태 줄에 있다
    }

    bool DestructionPreviewPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return DestructionPreviewViewModel::isProfilePath( assetPath );
    }

    ToolAssetLoadResult DestructionPreviewPanel::loadDocument( string_view path )
    {
        return loadModelDocument( _model, path );
    }

    ScenePreviewPolicy DestructionPreviewPanel::getPreviewPolicy() const
    {
        ScenePreviewPolicy policy = EditorPreviewPanel::getPreviewPolicy();
        policy._bPhysics          = true;
        policy._bPlay             = true;
        return policy;
    }

    EditorPreviewEnvironment DestructionPreviewPanel::getPreviewEnvironment() const
    {
        EditorPreviewEnvironment environment;
        environment._floorHeight = 0.0f; // 보이는 바닥이 정적 바디의 위 면과 같은 높이다
        return environment;
    }

    void DestructionPreviewPanel::populatePreviewScene( Scene& scene )
    {
        _model.populateScene( scene );
    }

    bool DestructionPreviewPanel::tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = float3{ 0.0f, kFrameCenterHeight, 0.0f };
        outRadius = kFrameRadius;
        return true;
    }

    void DestructionPreviewPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        beginPreviewFrame();
        drawDocumentOpenBar( "destruction" );

        if ( getLoadedAssetPath().empty() )
        {
            drawEmptyState( SW_LOCTEXT( "EditorDestruction", "OpenProfileHint", "Open a destruction profile (*.destruction.xml), then pick a mesh that has a .fracture beside it" ) );
            return;
        }

        ImGui::TextDisabled( "%s", getLoadedAssetPath().c_str() );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( isDocumentDirty() == false );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "destruction",
                                          SW_LOCTEXT( "EditorDestruction", "SaveTip", "Write the profile. The subject is placed again and breaks with the saved values" ) );
        }
        if ( drawDocumentFileButton( EditorDocumentFileAction::Reload, "destruction", SW_LOCTEXT( "EditorDestruction", "ReloadTip", "Read the profile file again and discard the edits" ) ) )
            _model.requestRespawn();
        drawUndoRedoButtons( "destruction", true );

        drawPreviewControls();

        // 왼쪽은 미리보기, 오른쪽은 프로필 편집 칸 — 좁은 창에서는 편집 칸이 뷰포트 아래로 내려간다.
        float2        viewSize    = computeViewportFillSize();
        const float32 editWidth   = EditorChrome::measureTextExtent( EditorTextExtent::ofText( kEditorColumns, 0.0f ) ).x;
        const bool    bSideBySide = viewSize._x > editWidth * 2.0f;
        if ( bSideBySide )
            viewSize._x -= editWidth + ImGui::GetStyle().ItemSpacing.x;
        else
            viewSize._y *= 0.5f;
        drawPreviewViewport( viewSize, false ); // 기즈모가 없다
        EditorAutomationTags::record( "destruction.previewScene" );
        drawOverlay();
        if ( bSideBySide )
            ImGui::SameLine();
        {
            const ScopedEditorChild childScope = EditorWidgets::beginChild( "##destructionProfileEditor", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( viewSize._y ) }, ImGuiChildFlags_Borders );
            drawProfileEditor();
        }
        _grid.endFrame();
        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void DestructionPreviewPanel::drawPreviewControls()
    {
        ImGui::TextUnformatted( SW_LOCTEXT( "EditorDestruction", "SubjectMesh", "Mesh to break (.mesh with a .fracture beside it)" ) );
        (void)EditorWidgets::drawTextField( "##destructionPreview.mesh", _model.editSubjectMeshPath(), EditorWidth::fill() );
        EditorAutomationTags::record( "destruction.meshField" );
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdText", "Spawn" ) } ) )
            _model.commitSubjectMeshPath();
        EditorAutomationTags::record( "destruction.spawn" );
        EditorWidgets::drawTooltip( SW_LOCTEXT( "EditorDestruction", "SpawnTip", "Place the mesh in the preview scene as a destructible that uses the open profile" ) );
        ImGui::SameLine();
        bool bAnchorBottom = _model.isBottomAnchored();
        if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCTEXT( "EditorDestruction", "AnchorBottom", "Anchor bottom" ), &bAnchorBottom } ) )
            _model.setBottomAnchored( bAnchorBottom );
        EditorAutomationTags::record( "destruction.anchorBottom" );
        EditorWidgets::drawTooltip( SW_LOCTEXT( "EditorDestruction", "AnchorBottomTip", "Pieces touching the lowest face hold the rest up (walls, pillars). Off: the whole object is loose (crates)" ) );

        if ( isDocumentLoadFailed() == false ) // 프로필을 읽지 못했으면 대상을 놓지 않는다
            _model.syncSubject( getPreviewScene(), getLoadedAssetPath() );
        _model.gatherPreview( getPreviewScene(), _previewState );
        if ( _previewState._bHasSubject == SW_FALSE )
        {
            ImGui::TextDisabled( "%s", SW_LOCTEXT( "EditorDestruction", "NoSubject", "No destructible yet - enter a mesh path and press Spawn" ) );
            return;
        }
        if ( EditorWidgets::drawButton( EditorButtonDesc::labeled( EditorButtonKind::Text, SW_LOCTEXT( "EditorDestruction", "Impact", "Impact" ),
                                                                   SW_LOCTEXT( "EditorDestruction", "ImpactTip", "Radial damage at the middle of the subject with the strain, radius and impulse below" ) ) ) )
            _model.applyImpact( getPreviewScene() );
        EditorAutomationTags::record( "destruction.impact" );
        if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonKind::Text, SW_LOCKEY( "EdVerb", "Reset" ), SW_LOCTEXT( "EditorDestruction", "ResetTip", "Place the subject again, intact" ) ) ) )
            _model.requestRespawn();
        EditorAutomationTags::record( "destruction.reset" );
        // 충격 값은 미리보기에서만 쓴다(문서가 아니다) — 되돌리기에 남기지 않는다.
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EditorDestruction", "ImpactStrain", "Strain" ) );
        EditorChrome::setNextItemWidthColumns( kThresholdColumns );
        (void)EditorWidgets::sliderFloat( SW_WIDGET_ID( "##impactStrain" ), &_model.editImpactStrain(), 0.0f, kMaxImpactStrain, "%.0f" );
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EditorDestruction", "ImpactRadius", "Radius (m)" ) );
        EditorChrome::setNextItemWidthColumns( kThresholdColumns );
        (void)EditorWidgets::sliderFloat( SW_WIDGET_ID( "##impactRadius" ), &_model.editImpactRadius(), 0.0f, kMaxImpactRadius, "%.2f" );
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EditorDestruction", "ImpactImpulse", "Impulse (N*s)" ) );
        EditorChrome::setNextItemWidthColumns( kThresholdColumns );
        (void)EditorWidgets::sliderFloat( SW_WIDGET_ID( "##impactImpulse" ), &_model.editImpactImpulse(), 0.0f, kMaxImpactImpulse, "%.0f" );

        drawFractureControls();

        if ( _previewState._bHasFractureData == SW_FALSE )
        {
            ImGui::TextDisabled( "%s", SW_LOCTEXT( "EditorDestruction", "NoFractureData", "No fracture data yet - the mesh needs a .fracture beside it (import the model with fracturing on)" ) );
            return;
        }
        ImGui::TextUnformatted( SW_LOCFORMAT( "EditorDestruction", "PieceCounts", "{pieceCount} pieces  {detachedCount} detached  {dynamicCount} moving bodies  {staticCount} anchored bodies",
                                              TextArgumentList()
                                                  .addInteger( "pieceCount", static_cast<int64>( _previewState._pieceCount ) )
                                                  .addInteger( "detachedCount", static_cast<int64>( _previewState._detachedPieceCount ) )
                                                  .addInteger( "dynamicCount", static_cast<int64>( _previewState._dynamicBodyCount ) )
                                                  .addInteger( "staticCount", static_cast<int64>( _previewState._staticBodyCount ) ) )
                                    .c_str() );
        // 겹쳐 그리기는 보기 설정이라 문서 · 되돌리기에 남기지 않는다.
        (void)EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCTEXT( "EditorDestruction", "DrawPieces", "Piece boxes" ) }, _model.editDrawPieces() );
        EditorAutomationTags::record( "destruction.drawPieces" );
        EditorWidgets::drawTooltip( SW_LOCTEXT( "EditorDestruction", "DrawPiecesTip", "Draw the bounds of every piece over the preview, where the piece is now" ) );
        ImGui::SameLine();
        (void)EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCTEXT( "EditorDestruction", "DrawLinks", "Links" ) }, _model.editDrawLinks() );
        EditorAutomationTags::record( "destruction.drawLinks" );
        EditorWidgets::drawTooltip( SW_LOCTEXT( "EditorDestruction", "DrawLinksTip", "Draw a line between the pieces that still hold together; a broken link disappears" ) );
    }

    void DestructionPreviewPanel::drawFractureControls()
    {
        // 조각 수 · 시드는 원본 모델의 임포트 예외로 간다(문서가 아니다) — 되돌리기는 인스펙터의 Import Settings 와 같은 작업 공간 단계다.
        ImGui::AlignTextToFramePadding(); // 새 줄의 첫 이름표 — 뒤의 입력 칸과 글 높이를 맞춘다
        ImGui::TextUnformatted( SW_LOCTEXT( "EditorDestruction", "RefracturePieces", "Pieces" ) );
        ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( kThresholdColumns );
        (void)EditorWidgets::inputInt( SW_WIDGET_ID( "##refracturePieces" ), &_model.editFracturePieceCount() );
        EditorAutomationTags::record( "destruction.refracturePieces" );
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EditorDestruction", "RefractureSeed", "Seed" ) );
        EditorChrome::setNextItemWidthColumns( kThresholdColumns );
        (void)EditorWidgets::inputInt( SW_WIDGET_ID( "##refractureSeed" ), &_model.editFractureSeed() );
        EditorAutomationTags::record( "destruction.refractureSeed" );
        if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled(
                 EditorButtonKind::Text, SW_LOCTEXT( "EditorDestruction", "Refracture", "Fracture again" ),
                 SW_LOCTEXT( "EditorDestruction", "RefractureTip", "Write the piece count and seed to the import settings of the source model and import it again; the .fracture beside the mesh is rebuilt" ) ) ) )
            (void)_model.rebuildFracture(); // 까닭은 상태 줄에 있다
        EditorAutomationTags::record( "destruction.refracture" );
    }

    void DestructionPreviewPanel::drawOverlay()
    {
        _model.collectOverlayLines( getPreviewScene(), _listOverlayLine );
        const float2 imagePosition = getPreviewViewport().getImagePosition();
        const float2 imageSize     = getPreviewViewport().getImageSize();
        const bool   bEmptyImage   = imageSize._x <= 0.0f || imageSize._y <= 0.0f;
        if ( _listOverlayLine.empty() || bEmptyImage )
            return;
        float4x4 viewProjection{};
        float3   eye{};
        getPreviewViewport().computeViewProjection( imageSize._x / imageSize._y, viewProjection, eye );
        ImDrawList* pDrawList = ImGui::GetWindowDrawList();
        pDrawList->PushClipRect( ImVec2( imagePosition._x, imagePosition._y ), ImVec2( imagePosition._x + imageSize._x, imagePosition._y + imageSize._y ), true );
        EditorProjectedLineRenderer renderer( pDrawList, viewProjection, imagePosition, imageSize );
        const float4                pieceColor = SW_THEME_COLOR( "Viewport", "Bone" ).toFloat4();
        const float4                linkColor  = SW_THEME_COLOR( "Viewport", "Joint" ).toFloat4();
        for ( const DestructionPreviewLine& line : _listOverlayLine )
        {
            renderer.drawLine( line._from, line._to, line._bLink != SW_FALSE ? linkColor : pieceColor );
        }
        pDrawList->PopClipRect();
    }

    bool DestructionPreviewPanel::tryGetOverlayLineCount( uint32& outCount ) const
    {
        if ( _previewState._bHasFractureData == SW_FALSE )
            return false;
        vector<DestructionPreviewLine> listLine;
        _model.collectOverlayLines( getPreviewScene(), listLine );
        outCount = static_cast<uint32>( listLine.size() );
        return true;
    }

    void DestructionPreviewPanel::drawSection( DestructionProfileSection section, const utf8* pTitle, Delegate<void( const PropertyInfo& )> onEdited )
    {
        EditorPropertyGridTarget target{};
        target._pInstance = _model.editSection( section );
        target._pType     = _model.getSectionType( section );
        target._onEdited  = std::move( onEdited );
        _grid.drawProperties( target, pTitle, _listNoDrawnName );
    }

    void DestructionPreviewPanel::drawProfileEditor()
    {
        // 절마다 편집 알림을 따로 받는다 — 격자는 고친 칸만 알려 주고 어느 절인지는 말하지 않는다.
        drawSection( DestructionProfileSection::Root, SW_LOCTEXT( "EditorDestruction", "SectionMaterial", "Material" ),
                     SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &DestructionPreviewViewModel::commitRootProperty, &_model ) );
        drawStrainThresholdList();
        drawSection( DestructionProfileSection::Links, SW_LOCTEXT( "EditorDestruction", "SectionLinks", "Links" ),
                     SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &DestructionPreviewViewModel::commitLinksProperty, &_model ) );
        drawSection( DestructionProfileSection::Impact, SW_LOCTEXT( "EditorDestruction", "SectionImpact", "Impact" ),
                     SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &DestructionPreviewViewModel::commitImpactProperty, &_model ) );
        drawSection( DestructionProfileSection::Debris, SW_LOCTEXT( "EditorDestruction", "SectionDebris", "Debris" ),
                     SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &DestructionPreviewViewModel::commitDebrisProperty, &_model ) );
        drawSection( DestructionProfileSection::Network, SW_LOCTEXT( "EditorDestruction", "SectionNetwork", "Network" ),
                     SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &DestructionPreviewViewModel::commitNetworkProperty, &_model ) );
    }

    void DestructionPreviewPanel::drawStrainThresholdList()
    {
        EditorWidgets::drawSectionHeader( SW_LOCTEXT( "EditorDestruction", "SectionStrain", "Strain thresholds" ) );
        const vector<float32>& listThreshold = _model.getStrainThresholdList();
        for ( uint32 depth = 0; depth < static_cast<uint32>( listThreshold.size() ); ++depth )
        {
            const ScopedEditorID idScope( static_cast<int32>( depth ) );
            float32              value = listThreshold[depth];
            ImGui::Text( "%u", depth );
            EditorWidgets::drawTooltip( SW_LOCTEXT( "EditorDestruction", "StrainDepthTip", "Strain at which a cluster of this depth splits (depth 0 is the whole object). Deeper clusters use the last value" ) );
            ImGui::SameLine();
            EditorChrome::setNextItemWidthColumns( kThresholdColumns );
            // 끄는 동안의 편집은 알림 창구가 구간 하나로 쥐어 놓을 때 되돌리기 한 단계가 된다.
            if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##threshold" ), &value, kThresholdDragSpeed, kMinThreshold, kMaxThreshold, "%.1f" ) )
                _model.setStrainThreshold( depth, value );
            EditorAutomationTags::recordFormat( "destruction.threshold.%#", depth );
        }
        if ( EditorWidgets::drawButton( EditorButtonDesc::labeled( EditorButtonKind::SmallText, SW_LOCTEXT( "EditorDestruction", "AddDepth", "Add depth" ),
                                                                   SW_LOCTEXT( "EditorDestruction", "AddDepthTip", "Give the next depth its own threshold (starts at the last value, so nothing changes until it is edited)" ) ) ) )
            _model.addStrainThreshold();
        EditorAutomationTags::record( "destruction.addThreshold" );
        {
            EditorButtonDesc removeButton = EditorButtonDesc::labeled( EditorButtonKind::SmallText, SW_LOCTEXT( "EditorDestruction", "RemoveDepth", "Remove depth" ),
                                                                       SW_LOCTEXT( "EditorDestruction", "RemoveDepthTip", "Drop the last threshold; that depth uses the value before it" ) );
            if ( listThreshold.size() < 2 )
                removeButton._pDisabledReason = SW_LOCTEXT( "EditorDestruction", "RemoveDepthNeedsTwo", "A profile keeps at least one threshold" );
            if ( EditorWidgets::drawInlineButton( removeButton ) )
                _model.removeStrainThreshold();
            EditorAutomationTags::record( "destruction.removeThreshold" );
        }
    }

    bool DestructionPreviewPanel::tryGetPieceCount( uint32& outCount ) const
    {
        DestructionPreviewState state;
        _model.gatherPreview( getPreviewScene(), state );
        if ( state._bHasFractureData == SW_FALSE )
            return false;
        outCount = state._pieceCount;
        return true;
    }

    bool DestructionPreviewPanel::tryGetDetachedPieceCount( uint32& outCount ) const
    {
        DestructionPreviewState state;
        _model.gatherPreview( getPreviewScene(), state );
        if ( state._bHasSubject == SW_FALSE )
            return false;
        outCount = state._detachedPieceCount;
        return true;
    }

    bool DestructionPreviewPanel::tryGetThresholdCount( uint32& outCount ) const
    {
        if ( getLoadedAssetPath().empty() || isDocumentLoadFailed() )
            return false;
        outCount = static_cast<uint32>( _model.getStrainThresholdList().size() );
        return true;
    }
} // namespace sw::editor
