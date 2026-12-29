/**
 * @file MeshPreviewPanel.cpp
 * @brief 메시 에셋(`*.mesh`)을 미리보기 씬에서 돌려 보고 LOD 단계를 골라 견주는 창입니다(유니티 모델 임포터 미리보기의 LOD 보기, 언리얼 Static Mesh 에디터의 LOD 선택에 해당합니다).
 * @details 메시 걸기 · 카메라 맞출 경계 · 고른 LOD 는 `MeshPreviewViewModel`(Model/, ImGui 없음)이 들고, 이 창은 그리기와 미리보기 씬 · 뷰포트만 쥔다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Mesh/Model/MeshPreviewViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class MeshPreviewPanel
     * @brief 연 메시를 미리보기 씬의 오브젝트 하나(`MeshComponent`)로 보이고, 단계별 정점 수와 임계값 표에서 LOD 를 골라 그 단계만 그리게 합니다.
     * @details 보기 전용이다. `.mesh` 는 모델 임포트의 산출물이라 이 창이 저장하지 않는다(원본을 다시 임포트하면 덮인다). Mesh 종류 중 `.mesh` 와 가닥 그룸 `.groom` 만 문서로 받는다
     *          (`canAcceptDocumentPath`: 같은 종류에 모델 원본 `.fbx` · `.gltf` 도 있다). LOD 는 씬 단위로 고정한다(`MeshLODSubsystem::setForcedLOD`) — 화면 크기로 고르는 자동 선택은
     *          창이 "Auto" 일 때만 돈다. 그룸을 열면 LOD 표 대신 가닥 수 · 가닥당 점 수와 미리보기 굵기를 보인다(언리얼 Groom 에디터의 가닥 통계 · 굵기 미리보기 자리).
     */
    class MeshPreviewPanel : public EditorPreviewPanel
    {
    private:
        /// @brief 메시를 읽기 전 카메라가 담을 반지름(미터)입니다 — 읽힌 뒤 메시 경계로 다시 맞춘다.
        static constexpr float32 kDefaultFrameRadius = 1.0f;
        /// @brief 가닥 굵기 슬라이더의 범위(밀리미터)입니다 — 머리카락 한 올(0.1 mm)에서 굵은 털 묶음(20 mm)까지.
        static constexpr float32 kMinGroomWidthMillimeters = 0.1f;
        static constexpr float32 kMaxGroomWidthMillimeters = 20.0f;
        /// @brief 미터를 밀리미터로 바꾸는 배율입니다(굵기는 컴포넌트가 미터로 든다).
        static constexpr float32 kMillimetersPerMeter = 1000.0f;

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "mesh_preview";

        MeshPreviewPanel();

        const utf8* getPanelTitle() const override { return "Mesh Preview"; }

        /** @brief 미리보기 메시의 LOD 0 정점 수입니다. 아직 읽는 중이거나 읽지 못했거나 씬이 없으면 false 입니다(감시 값 `Editor.MeshPreviewVertexCount`). */
        [[nodiscard]] bool tryGetPreviewVertexCount( uint32& outCount ) const;
        /** @brief 미리보기 메시가 지금 그리는 LOD 단계입니다. 없으면 false 입니다(감시 값 `Editor.MeshPreviewDrawnLOD`). */
        [[nodiscard]] bool tryGetPreviewDrawnLOD( uint32& outLOD ) const;
        /** @brief 연 그룸의 가닥 수입니다. 연 문서가 그룸이 아니거나 읽지 못했으면 false 입니다(감시 값 `Editor.MeshPreviewGroomStrands`). */
        [[nodiscard]] bool tryGetPreviewGroomStrandCount( uint32& outCount ) const;

    protected:
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& /*writer*/ ) override { return false; }
        bool               canSaveDocument() const override { return false; }
        bool               canAcceptDocumentPath( string_view assetPath ) const override;

        /** @brief 구경 바닥을 끕니다 — 메시 원점이 바닥에 겹쳐 가리지 않게 한다. */
        EditorPreviewEnvironment getPreviewEnvironment() const override;

        /** @brief 미리보기 씬에 메시 오브젝트 하나(`PreviewSubject`)를 스폰합니다. */
        void populatePreviewScene( Scene& scene ) override;

        /** @brief 맞춤(F)과 창을 처음 열 때의 카메라가 담을 구입니다. */
        bool tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override;

    private:
        ReadResult loadDocument( string_view path ) override;
        /** @brief 미리보기 메시가 지금 문서를 그리게 하고 읽힌 뒤 한 번 카메라를 맞춥니다. */
        void syncPreviewSubject();
        void drawLODTable();
        /** @brief 연 그룸의 가닥 수 · 가닥당 점 수와 미리보기 굵기 슬라이더를 그립니다. */
        void drawGroomInfo();

    private:
        MeshPreviewViewModel             _model;
        float3                           _frameCenter; ///< 맞춤(F)이 담을 구의 중심 — 대상을 바꿀 때 그 경계 구로 정한다
        float32                          _frameRadius;
        MeshPreviewViewModel::LODState   _lodState;   ///< 프레임마다 다시 채운다(LOD 표가 그린다)
        MeshPreviewViewModel::GroomState _groomState; ///< 프레임마다 다시 채운다(그룸 문서일 때 그린다)
    };

    SW_EDITOR_PANEL( MeshPreviewPanel, MeshPreviewPanel::kPanelID, EditorPanelCategory::Tool, MeshPreview );
    SW_AUTOMATION_PANEL_WATCH( editorMeshPreviewVertexCount, "Editor.MeshPreviewVertexCount",
                               "LOD 0 vertices of the mesh in the Mesh Preview panel (fails while the panel is closed, has no preview scene or the mesh is not read yet)",
                               MeshPreviewPanel, &MeshPreviewPanel::tryGetPreviewVertexCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorMeshPreviewDrawnLOD, "Editor.MeshPreviewDrawnLOD", "LOD level the Mesh Preview panel mesh draws now (fails while the mesh is not read yet)",
                               MeshPreviewPanel, &MeshPreviewPanel::tryGetPreviewDrawnLOD, Render );
    SW_AUTOMATION_PANEL_WATCH( editorMeshPreviewSceneFrames, "Editor.MeshPreviewSceneFrames", "Frames the Mesh Preview panel asked the renderer to draw its preview scene",
                               MeshPreviewPanel, &EditorPreviewPanel::getPreviewSceneFrameCount, Render );
    SW_AUTOMATION_PANEL_WATCH( editorMeshPreviewGroomStrands, "Editor.MeshPreviewGroomStrands",
                               "Strands of the groom open in the Mesh Preview panel (fails while the panel is closed, the document is a mesh or the groom was not read)", MeshPreviewPanel,
                               &MeshPreviewPanel::tryGetPreviewGroomStrandCount, Simulation );

    MeshPreviewPanel::MeshPreviewPanel()
        : EditorPreviewPanel{ EditorAssetType{ MeshAssetFormat::kAssetType }, EditorDocumentLoadPolicy::OnFocus }
        , _model{}
        , _frameCenter{}
        , _frameRadius{ kDefaultFrameRadius }
        , _lodState{}
        , _groomState{}
    {
    }

    void MeshPreviewPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        beginPreviewFrame();
        drawDocumentOpenBar( "mesh" );

        if ( getLoadedAssetPath().empty() )
        {
            drawEmptyState( SW_LOCKEY( "EdLabel", "OpenAMeshAssetToLookAtIt" ) );
            return;
        }

        ImGui::TextDisabled( "%s", getLoadedAssetPath().c_str() );
        if ( drawDocumentFileButton( EditorDocumentFileAction::Reload, "mesh", SW_LOCKEY( "EdTip", "ReadTheMeshFileAgainAfterImporting" ) ) )
            _model.requestResync(); // 다시 임포트한 메시를 미리보기에 다시 건다

        syncPreviewSubject();
        _model.gatherGroom( getPreviewScene(), _groomState );
        _model.gatherLOD( getPreviewScene(), _lodState );
        if ( _groomState._bGroom != SW_FALSE )
            drawGroomInfo(); // 그룸에는 LOD 가 없다 — 표 대신 가닥 값을 보인다
        else if ( _lodState._bHasSubject != SW_FALSE )
            drawLODTable();
        _model.applyLODChoice( getPreviewScene() );

        const float2 viewSize = computeViewportFillSize();
        drawPreviewViewport( viewSize, false ); // 기즈모가 없다
        EditorAutomationTags::record( "mesh.previewScene" );
        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void MeshPreviewPanel::drawLODTable()
    {
        if ( _lodState._bMeshRead == SW_FALSE )
        {
            ImGui::TextDisabled( _lodState._bLoading != SW_FALSE ? "Reading the mesh..." : "The mesh could not be read" );
            return;
        }

        int32& lodChoice = _model.editLODChoice();
        if ( EditorWidgets::drawToggle( { EditorToggleType::Radio, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Auto" ), "Auto" ), nullptr, lodChoice == MeshPreviewViewModel::kAutoLOD } ) )
            lodChoice = MeshPreviewViewModel::kAutoLOD;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "PickTheLevelByTheScreenSize" ) );
        const uint32 lodCount = _lodState._lodCount;
        for ( uint32 lod = 0; lod < lodCount; ++lod )
        {
            fixed_string<constant::buffer::kMax32> label;
            formatstring( label, "LOD %#", lod );
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( label.c_str() ) );
            if ( EditorWidgets::drawToggle( { EditorToggleType::Radio, label.c_str(), nullptr, lodChoice == static_cast<int32>( lod ) } ) )
                lodChoice = static_cast<int32>( lod );
        }
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "DrawingLOD", TextArgumentList().addInteger( "lod", static_cast<int64>( _lodState._drawnLOD ) ).addInteger( "count", lodCount ) ).c_str() );

        ImGui::BulletText( "%s", SW_LOCKEYFORMAT( "EdFormat", "LODVerticesTriangles", TextArgumentList().addInteger( "vertexCount", static_cast<int64>( _lodState._vertexCount ) ).addInteger( "indexCount", static_cast<int64>( _lodState._triangleCount ) ) ).c_str() );
        uint32 lod = 1;
        for ( const MeshPreviewViewModel::LODState::Row& level : _lodState._listLOD )
        {
            ImGui::BulletText( "%s", SW_LOCKEYFORMAT( "EdFormat", "LODVerticesTrianglesFrom", TextArgumentList().addInteger( "lod", static_cast<int64>( lod ) ).addInteger( "vertexCount", static_cast<int64>( level._vertexCount ) ).addInteger( "indexCount", static_cast<int64>( level._triangleCount ) ).addDecimal( "error", static_cast<float64>( level._error ), 4 ) ).c_str() );
            ++lod;
        }
        if ( lodCount == 1 )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "ThisMeshHasOneLevelSetLODRatios" ) );
    }

    void MeshPreviewPanel::drawGroomInfo()
    {
        if ( _groomState._bRead == SW_FALSE )
        {
            ImGui::TextDisabled( "%s", SW_LOCTEXT( "EditorMeshPreview", "GroomReadFailed", "The groom could not be read - see the log" ) );
            return;
        }
        ImGui::BulletText( "%s", SW_LOCFORMAT( "EditorMeshPreview", "GroomStrands", "{strandCount} strands  {pointCount} points per strand",
                                               TextArgumentList().addInteger( "strandCount", static_cast<int64>( _groomState._strandCount ) ).addInteger( "pointCount", static_cast<int64>( _groomState._pointCount ) ) )
                                     .c_str() );
        // 굵기는 그룸 에셋이 아니라 그리는 컴포넌트의 값이다 — 미리보기에서만 바꿔 보고 저장하지 않는다(쓰는 씬의 Strand Hair 컴포넌트가 제 굵기를 든다).
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EditorMeshPreview", "GroomWidth", "Strand width (mm)" ),
                                        SW_LOCTEXT( "EditorMeshPreview", "GroomWidthTip", "Root width of the previewed strands. Preview only - a scene's Strand Hair component keeps its own width" ) );
        float32 widthMillimeters = _groomState._width * kMillimetersPerMeter;
        EditorWidth::fill().applyToNextItem();
        if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##groomWidth" ), &widthMillimeters, kMinGroomWidthMillimeters, kMaxGroomWidthMillimeters, "%.2f" ) )
            _model.setGroomWidth( getPreviewScene(), widthMillimeters / kMillimetersPerMeter );
        EditorAutomationTags::record( "mesh.groomWidth" );
    }

    bool MeshPreviewPanel::tryGetPreviewGroomStrandCount( uint32& outCount ) const
    {
        MeshPreviewViewModel::GroomState state;
        _model.gatherGroom( getPreviewScene(), state );
        if ( state._bRead == SW_FALSE )
            return false;
        outCount = state._strandCount;
        return true;
    }

    bool MeshPreviewPanel::tryGetPreviewVertexCount( uint32& outCount ) const
    {
        MeshPreviewViewModel::LODState state;
        _model.gatherLOD( getPreviewScene(), state );
        if ( state._bMeshRead == SW_FALSE )
            return false;
        outCount = state._vertexCount;
        return true;
    }

    bool MeshPreviewPanel::tryGetPreviewDrawnLOD( uint32& outLOD ) const
    {
        MeshPreviewViewModel::LODState state;
        _model.gatherLOD( getPreviewScene(), state );
        if ( state._bMeshRead == SW_FALSE )
            return false;
        outLOD = state._drawnLOD;
        return true;
    }

    bool MeshPreviewPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return MeshAssetFormat::isMeshAssetPath( assetPath ) || MeshPreviewViewModel::isGroomPath( assetPath );
    }

    ReadResult MeshPreviewPanel::loadDocument( string_view path )
    {
        return loadModelDocument( _model, path );
    }

    EditorPreviewEnvironment MeshPreviewPanel::getPreviewEnvironment() const
    {
        EditorPreviewEnvironment environment{};
        environment._bFloor = false;
        return environment;
    }

    void MeshPreviewPanel::populatePreviewScene( Scene& scene )
    {
        _model.populateScene( scene );
        _frameCenter = float3{};
        _frameRadius = kDefaultFrameRadius;
    }

    void MeshPreviewPanel::syncPreviewSubject()
    {
        const bool bDocumentReady = getLoadedAssetPath().empty() == false && isDocumentLoadFailed() == false;
        if ( bDocumentReady == false )
            return;
        float3  center{};
        float32 radius{ 0.0f };
        if ( _model.syncSubject( getPreviewScene(), getLoadedAssetPath(), center, radius ) == false )
            return;
        _frameCenter = center;
        _frameRadius = radius;
        getPreviewViewport().frameSphere( center, radius );
    }

    bool MeshPreviewPanel::tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = _frameCenter;
        outRadius = _frameRadius;
        return _frameRadius > 0.0f;
    }
} // namespace sw::editor
