#include "pch.h"

#include "Core/Foundation/TypeAliases.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/PropertyGrid/EditorPropertyGrid.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Panels/VFX/Model/VFXPreviewViewModel.h"
#include "Editor/SelfTest/EditorSelfTestInput.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/VFX/VFXEffectDef.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class VFXPreviewPanel
     * @brief 연 효과를 미리보기 씬의 오브젝트 하나(`VFXComponent`)로 재생하고, 방출기 목록과 살아 있는 입자 수를 보입니다.
     * @details 보기 전용이다. 효과 파일은 데이터 종류(`vfx`)라 카탈로그 편집기가 고친다 — 같은 파일을 두 편집기가 쥐지 않게 이 창은 저장하지 않는다.
     *          카탈로그 편집기(또는 바깥)에서 저장하면 파일 감시가 알리고 내용 해시가 바뀐 것을 본 이 창이 스스로 다시 읽어 다시 건다(`VFXPreviewViewModel::pollFileChanged`). Reload 는 손으로 다시 읽기다. Data 종류 중 `*.vfx.xml` 만 문서로 받는다(`canAcceptDocumentPath`).
     */
    class VFXPreviewPanel : public EditorPreviewPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelRegistrySubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "vfx_preview";

        VFXPreviewPanel();

        const utf8* getPanelTitle() const override { return "VFX Preview"; }
        void        drawDocumentContent() override;
        /** @brief 고친 효과 원문을 씁니다. 저장한 파일을 공유 캐시가 다시 읽고(`onDocumentSaved`) 미리보기가 다음 그리기에 다시 건다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        /** @brief 고른 방출기 번호입니다. 없으면 -1 입니다(감시 값 `Editor.VFXSelectedEmitter`). */
        int32 getSelectedEmitter() const;
        /** @brief 방출기 수입니다(편집 중인 원문, 감시 값 `Editor.VFXEmitterCount`). */
        uint32 getEmitterCount() const { return static_cast<uint32>( _model.getEmitterRows().size() ); }

        /**
         * @brief 미리보기 효과가 이번 재생에서 만든 입자 수입니다(일정에서 오므로 CPU · GPU 방출기가 같다). 미리보기 씬이 없으면 false 입니다(감시 값 `Editor.VFXPreviewParticleCount`).
         * @details GPU 방출기의 살아 있는 수는 GPU 버퍼에만 있어 게임 스레드가 모른다 — 그린 것은 감시 값 `Editor.VFXPreviewSceneFrames` 와 캡처로 본다.
         */
        [[nodiscard]] bool findPreviewSpawnedParticleCount( uint64& outCount ) const;
        /** @brief 효과 파일이 바뀌어 스스로 다시 읽은 횟수입니다(감시 값 `Editor.VFXPreviewAutoReloadCount`). */
        uint32 getAutoReloadCount() const { return _autoReloadCount; }
        /** @brief 격리한 방출기 번호입니다(`VFXPreviewViewModel::kNoSolo` 면 없음 — 감시 값 `Editor.VFXPreviewSoloEmitter`). */
        int32 getSoloEmitter() const { return _model.getSoloEmitter(); }
        /** @brief 미리보기 효과에서 켜진 방출기 수입니다. 미리보기 씬이 없으면 false 입니다(감시 값 `Editor.VFXPreviewEnabledEmitterCount`). */
        [[nodiscard]] bool findEnabledEmitterCount( uint32& outCount ) const;
        /** @brief 캐릭터 타깃 몸이 미리보기 씬에 있으면 true 입니다(감시 값 `Editor.VFXPreviewHasTarget`). */
        [[nodiscard]] bool hasPreviewTarget() const { return _model.hasTarget( getPreviewScene() ); }

    private:
        bool                canAcceptDocumentPath( string_view assetPath ) const override;
        ToolAssetLoadResult loadDocument() override;
        string              captureDocumentText() const override { return _model.captureText(); }
        void                applyDocumentText( string_view text ) override { _model.applyText( text ); }
        /** @brief 방출기 편집 칸(고른 방출기의 프로퍼티 · 복사 · 빼기)을 그립니다. 고칠 수 없는 효과면 까닭을 보인다. */
        void drawEmitterEditor();
        void onEmitterPropertyEdited( const PropertyInfo& property );
        /** @brief 미리보기 씬에 효과 오브젝트 하나(`PreviewSubject`)를 스폰합니다. */
        void populatePreviewScene( Scene& scene ) override;
        /** @brief 맞춤(F)과 창을 처음 열 때의 카메라가 담을 구입니다. */
        bool findPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override;

    private:
        VFXPreviewViewModel _model;
        EditorPropertyGrid  _grid;
        uint32              _autoReloadCount; ///< 파일이 바뀌어 다시 읽은 횟수
    };

    namespace
    {
        struct VFXPreviewPanelInternal
        {
            /// @brief 화면에 담을 반지름(미터)입니다 — 효과는 원점에 서고, 표본 효과의 불꽃이 1 m 남짓 솟는다.
            static constexpr float32 kFrameRadius = 1.5f;
            /// @brief 뷰포트의 최소 높이(96 DPI 기준 픽셀)입니다. 창이 낮아도 이만큼은 그린다.
            static constexpr float32 kMinViewportHeight = 160.0f;
            /// @brief 방출기 편집 칸의 폭(글자 수)입니다. 창 폭이 이 두 배보다 좁으면 편집 칸이 뷰포트 아래로 내려간다.
            static constexpr float32 kEditorColumns = 48.0f;

            [[nodiscard]] static bool readEmitterCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VFXPreviewPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getEmitterCount() );
                return true;
            }

            [[nodiscard]] static bool readSelectedEmitter( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VFXPreviewPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getSelectedEmitter() );
                return true;
            }

            /** @brief 열린 VFX 미리보기 창입니다. 닫혔으면 nullptr 입니다. */
            [[nodiscard]] static const VFXPreviewPanel* findOpenPanel()
            {
                return EditorPanelRegistrySubsystem::findOpenPanelInEditorScope<VFXPreviewPanel>();
            }

            [[nodiscard]] static bool readParticleCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VFXPreviewPanel* pPanel = findOpenPanel();
                uint64                 count{ 0 };
                if ( pPanel == nullptr || pPanel->findPreviewSpawnedParticleCount( count ) == false )
                    return false;
                outValue = static_cast<float64>( count );
                return true;
            }

            /** @brief 창이 지금 연 문서가 `gv_editorWatchAsset`(에셋 id)이면 1 입니다. */
            [[nodiscard]] static bool readDocumentIsWatchAsset( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VFXPreviewPanel* pPanel = findOpenPanel();
                return pPanel != nullptr && pPanel->readDocumentIsWatchAsset( outValue );
            }

            /** @brief 효과 파일이 바뀌어 창이 스스로 다시 읽은 횟수입니다(감시 값 `Editor.VFXPreviewAutoReloadCount`). */
            [[nodiscard]] static bool readAutoReloadCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VFXPreviewPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getAutoReloadCount() );
                return true;
            }

            [[nodiscard]] static bool readSoloEmitter( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VFXPreviewPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getSoloEmitter() );
                return true;
            }

            [[nodiscard]] static bool readEnabledEmitterCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VFXPreviewPanel* pPanel = findOpenPanel();
                uint32                 count{ 0 };
                if ( pPanel == nullptr || pPanel->findEnabledEmitterCount( count ) == false )
                    return false;
                outValue = static_cast<float64>( count );
                return true;
            }

            [[nodiscard]] static bool readHasTarget( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VFXPreviewPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = pPanel->hasPreviewTarget() ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readPreviewSceneFrames( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VFXPreviewPanel* pPanel = findOpenPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getPreviewViewport().getSubmittedFrameCount() );
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( VFXPreviewPanel, VFXPreviewPanel::kPanelID, EditorPanelCategory::Tool, 1310 );
    SW_AUTOMATION_WATCH( editorVFXPreviewParticleCount, "Editor.VFXPreviewParticleCount",
                         "Particles the effect in the VFX Preview panel spawned this run, CPU and GPU emitters alike (fails while the panel is closed or has no preview scene)",
                         &VFXPreviewPanelInternal::readParticleCount, Render );
    SW_AUTOMATION_WATCH( editorVFXPreviewDocumentIsWatchAsset, "Editor.VFXPreviewDocumentIsWatchAsset",
                         "1 when the effect open in the VFX Preview panel is gv_editorWatchAsset and it loaded", &VFXPreviewPanelInternal::readDocumentIsWatchAsset, Simulation );
    SW_AUTOMATION_WATCH( editorVFXPreviewAutoReloadCount, "Editor.VFXPreviewAutoReloadCount", "Times the VFX Preview panel re-read its effect because the file changed on disk",
                         &VFXPreviewPanelInternal::readAutoReloadCount, Simulation );
    SW_AUTOMATION_WATCH( editorVFXPreviewSceneFrames, "Editor.VFXPreviewSceneFrames", "Frames the VFX Preview panel asked the renderer to draw its preview scene",
                         &VFXPreviewPanelInternal::readPreviewSceneFrames, Render );
    SW_AUTOMATION_WATCH( editorVFXEmitterCount, "Editor.VFXEmitterCount", "Emitters of the effect text the VFX Preview panel edits (fails while the panel is closed)", &VFXPreviewPanelInternal::readEmitterCount, Simulation );
    SW_AUTOMATION_WATCH( editorVFXSelectedEmitter, "Editor.VFXSelectedEmitter", "Emitter the VFX Preview panel edits (-1: none)", &VFXPreviewPanelInternal::readSelectedEmitter, Simulation );
    SW_AUTOMATION_WATCH( editorVFXPreviewSoloEmitter, "Editor.VFXPreviewSoloEmitter", "Emitter the VFX Preview panel isolates (-1: none)", &VFXPreviewPanelInternal::readSoloEmitter, Simulation );
    SW_AUTOMATION_WATCH( editorVFXPreviewEnabledEmitterCount, "Editor.VFXPreviewEnabledEmitterCount", "Emitters of the VFX Preview effect that are enabled (isolation turns the others off)",
                         &VFXPreviewPanelInternal::readEnabledEmitterCount, Simulation );
    SW_AUTOMATION_WATCH( editorVFXPreviewHasTarget, "Editor.VFXPreviewHasTarget", "1 when the VFX Preview scene has a character target the effect rides on", &VFXPreviewPanelInternal::readHasTarget, Simulation );

    VFXPreviewPanel::VFXPreviewPanel()
        : EditorPreviewPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, false }
        , _model{}
        , _grid{}
        , _autoReloadCount{ 0 }
    {
        _model.bindDocumentEditRecorder( getDocumentEditRecorder() );
    }

    bool VFXPreviewPanel::saveDocument( AssetWriter& writer )
    {
        return _model.saveDocument( writer );
    }

    int32 VFXPreviewPanel::getSelectedEmitter() const
    {
        const optional<uint32> selected = _model.getSelectedEmitter();
        return selected.has_value() ? static_cast<int32>( *selected ) : VFXPreviewViewModel::kNoSolo;
    }

    void VFXPreviewPanel::onEmitterPropertyEdited( const PropertyInfo& property )
    {
        _model.commitEmitterProperty( property );
    }

    void VFXPreviewPanel::drawEmitterEditor()
    {
        if ( _model.isEditable() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdVFX", "NotEditable" ) );
            return;
        }
        if ( _model.getBaseID().empty() == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "InheritsFrom", TextArgumentList().addText( "base", _model.getBaseID().c_str() ) ).c_str() );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdText", "InheritsFromTip" ) );
        }
        if ( _model.getSelectedEmitter().has_value() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdVFX", "SelectEmitter" ) );
            return;
        }
        const bool bDuplicate = EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Duplicate" ), "DuplicateEmitter" ) } );
        EditorSelfTestMarks::record( "vfx.duplicateEmitter" );
        ImGui::SameLine();
        bool bRemove = false;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _model.getEmitterRows().size() < 2 ); // 방출기 없는 효과는 로드 오류다
            bRemove                               = EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), "RemoveEmitter" ) } );
        }
        EditorSelfTestMarks::record( "vfx.removeEmitter" );
        _grid.drawSearchBar( "vfx.search" );
        EditorPropertyGridTarget target{};
        target._pInstance = _model.editSelectedEmitter();
        target._pType     = VFXPreviewViewModel::getEmitterType();
        target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &VFXPreviewPanel::onEmitterPropertyEdited, this );
        _grid.drawProperties( target, nullptr, _model.collectHiddenProperties() );
        // 원소 주소가 바뀌는 편집은 그리드를 다 그린 뒤에 한다
        if ( bDuplicate )
            _model.duplicateSelectedEmitter();
        else if ( bRemove )
            _model.removeSelectedEmitter();
    }

    void VFXPreviewPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        beginPreviewFrame();
        drawDocumentOpenBar( "vfx" );

        if ( getLoadedAssetPath().empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLabel", "OpenAVfxXmlEffectToPlayIt" ) );
            return;
        }

        // 효과 파일이 바뀌었으면(카탈로그 편집기의 저장) 다시 읽고 다시 건다 — Reload 를 누르지 않아도 된다.
        if ( isDocumentDirty() == false && _model.pollFileChanged() ) // 고치는 중이면 바깥 저장이 편집을 덮지 않는다
        {
            VFXPreviewViewModel::applySavedAsset( getLoadedAssetPath() );
            reloadDocument();
            _model.requestResync();
            ++_autoReloadCount;
        }
        ImGui::TextDisabled( "%s", getLoadedAssetPath().c_str() );
        if ( drawDocumentFileButton( EditorDocumentFileAction::Reload, "vfx", SW_LOCKEY( "EdTip", "ReadTheEffectFileAgainAfterSaving" ) ) )
            _model.requestResync(); // 다시 읽은 효과를 미리보기에 다시 건다
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Restart" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Restart" ) } ) )
            VFXPreviewViewModel::restartSubject( getPreviewScene() );
        EditorSelfTestMarks::record( "vfx.restart" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "PlayTheEffectAgainFromTheStart" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Stop" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Stop" ) } ) )
            VFXPreviewViewModel::stopSubject( getPreviewScene() );
        EditorSelfTestMarks::record( "vfx.stop" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "StopAndClearTheParticles" ) );
        ImGui::SameLine();
        // GPU 방출기의 살아 있는 입자는 GPU 버퍼에만 있다 — 이번 재생에서 만든 수(일정)와 CPU 방출기의 살아 있는 수를 따로 보인다.
        VFXPreviewSubjectStats stats;
        (void)VFXPreviewViewModel::findSubjectStats( getPreviewScene(), stats ); // 효과가 없으면 0 으로 보인다
        const uint32 spawnedCount = static_cast<uint32>( stats._spawnedCount );  // 표시용 — 한 재생에 40 억을 넘지 않는다
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "SpawnedCPUAlive", TextArgumentList().addInteger( "spawnedCount", static_cast<int64>( spawnedCount ) ).addInteger( "subject", static_cast<int64>( stats._cpuAliveCount ) ) ).c_str() );

        // 방출기 줄마다 격리(Solo) 토글 — 켜면 그 방출기만 돈다(언리얼 Niagara 의 Isolate). 저장되는 효과는 바뀌지 않는다.
        const vector<VFXPreviewEmitterRow>& listRow = _model.getEmitterRows();
        for ( size_t rowIndex = 0; rowIndex < listRow.size(); ++rowIndex )
        {
            const VFXPreviewEmitterRow& row = listRow[rowIndex];
            const EditorIDScope         idScope( static_cast<int32>( rowIndex ) );
            const bool                  bSolo = _model.getSoloEmitter() == static_cast<int32>( rowIndex );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Chip, SW_LOCKEY( "EdVFX", "Solo" ), bSolo } ) )
                _model.toggleSolo( static_cast<int32>( rowIndex ) ); // 보기 상태 — 되돌리기에 남기지 않는다
            EditorSelfTestMarks::recordFormat( "vfx.solo.%#", rowIndex );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdVFX", "SoloTip" ) );
            ImGui::SameLine();
            const string text         = SW_LOCKEYFORMAT( "EdFormat", "Max", TextArgumentList().addText( "name", row._name.c_str() ).addText( "blend", row._bAdditive ? "additive" : "alpha" ).addText( "looping", row._bLooping ? "yes" : "no" ).addInteger( "maxParticles", static_cast<int64>( row._maxParticles ) ).addText( "texturePath", row._texturePath.c_str() ) );
            const bool   bIsolatedOut = _model.getSoloEmitter() != VFXPreviewViewModel::kNoSolo && bSolo == false;
            bool         bPicked      = false;
            {
                EditorStyleScope textColor;
                if ( bIsolatedOut )
                    textColor.push( EditorStyleColor{ ImGuiCol_Text, SW_THEME_COLOR( "Base", "TextMuted" ) } ); // 격리로 꺼진 방출기는 흐리게
                bPicked = EditorWidgets::drawSelectable( { text.c_str(), getSelectedEmitter() == static_cast<int32>( rowIndex ) } );
            }
            EditorSelfTestMarks::recordFormat( "vfx.emitter.%#", rowIndex );
            if ( bPicked )
                _model.selectEmitter( static_cast<uint32>( rowIndex ) ); // 보기 상태 — 되돌리기에 남기지 않는다
        }

        // 캐릭터 타깃: 애니메이션이 도는 몸에 효과를 붙여 원을 돌린다(트레일 · 잔상 · 손 효과 — 언리얼 Niagara 미리보기의 Preview Mesh). 멈춤 · 한 프레임은 뷰포트 위 재생 막대.
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdVFX", "TargetLabel" ), SW_LOCKEY( "EdVFX", "TargetTip" ) );
        const utf8* const pSpawn = SW_LOCKEY( "EdText", "Spawn" );
        (void)EditorWidgets::drawTextField( "##vfxPreview.target", _model.editTargetPrefabPath(), ImGui::GetContentRegionAvail().x - EditorChrome::measureSmallButton( pSpawn ) - ImGui::GetStyle().ItemSpacing.x );
        EditorDropResult drop{};
        if ( EditorInputGUI::acceptDrop( EditorDropTargetDesc{ EditorPayloadKindSet{ EditorPayloadKind::Asset }, ".prefab.xml" }, drop ) )
            _model.editTargetPrefabPath() = drop._name;
        EditorSelfTestMarks::record( "vfx.targetField" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, pSpawn } ) )
            _model.spawnTargetFromField(); // 빈 칸이면 타깃을 치운다
        EditorSelfTestMarks::record( "vfx.targetSpawn" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdVFX", "TargetSpawnTip" ) );

        if ( isDocumentLoadFailed() == false ) // 읽지 못한 효과는 걸지 않는다
        {
            _model.syncEffect( getPreviewScene(), getLoadedAssetPath(), EditorWidgets::getEditInteraction(), isDocumentDirty() );
            _model.syncPlayback( getPreviewScene(), ImGui::GetIO().DeltaTime );
        }
        // 왼쪽은 미리보기, 오른쪽은 고른 방출기의 편집 칸 — 좁은 창에서는 편집 칸이 뷰포트 아래로 내려간다.
        float2        viewSize    = computeViewportFillSize( VFXPreviewPanelInternal::kMinViewportHeight * EditorThemeUtil::getDPIScale() );
        const float32 editWidth   = EditorChrome::measureTextExtent( EditorTextExtent::ofText( VFXPreviewPanelInternal::kEditorColumns, 0.0f ) ).x;
        const bool    bSideBySide = viewSize._x > editWidth * 2.0f;
        if ( bSideBySide )
            viewSize._x -= editWidth + ImGui::GetStyle().ItemSpacing.x;
        else
            viewSize._y *= 0.5f;
        drawPreviewViewport( viewSize, false ); // 기즈모가 없다
        EditorSelfTestMarks::record( "vfx.previewScene" );
        if ( bSideBySide )
            ImGui::SameLine();
        {
            const EditorChildScope childScope = EditorWidgets::beginChild( "##vfxEmitterEditor", ImVec2{ 0.0f, viewSize._y }, ImGuiChildFlags_Borders );
            drawEmitterEditor();
        }
        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    bool VFXPreviewPanel::findPreviewSpawnedParticleCount( uint64& outCount ) const
    {
        VFXPreviewSubjectStats stats;
        if ( VFXPreviewViewModel::findSubjectStats( getPreviewScene(), stats ) == false )
            return false;
        outCount = stats._spawnedCount;
        return true;
    }

    bool VFXPreviewPanel::findEnabledEmitterCount( uint32& outCount ) const
    {
        VFXPreviewSubjectStats stats;
        if ( VFXPreviewViewModel::findSubjectStats( getPreviewScene(), stats ) == false )
            return false;
        outCount = stats._enabledEmitterCount;
        return true;
    }

    bool VFXPreviewPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return StringUtil::endsWith( assetPath, VFXEffectDef::kExtension );
    }

    ToolAssetLoadResult VFXPreviewPanel::loadDocument()
    {
        const string path = acceptDocumentToLoad();
        if ( path.empty() )
            return ToolAssetLoadResult::Missing;
        return _model.loadAsset( path );
    }

    void VFXPreviewPanel::populatePreviewScene( Scene& scene )
    {
        _model.populateScene( scene );
    }

    bool VFXPreviewPanel::findPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = float3{ 0.0f, VFXPreviewPanelInternal::kFrameRadius * 0.5f, 0.0f };
        outRadius = VFXPreviewPanelInternal::kFrameRadius;
        return true;
    }
} // namespace sw::editor
