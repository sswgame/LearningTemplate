#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Material/MaterialGraphDef.h"
#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Widgets/EditorNodeGraphID.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorNodeGraphRules.h"
#include "Editor/Panels/Asset/Material/Model/MaterialGraphViewModel.h"
#include "Editor/Panels/Asset/Material/Model/MaterialPreviewInputs.h"
#include "Editor/Panels/Asset/Material/Model/MaterialViewModel.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace sw::editor
{
    /**
     * @class MaterialGraphPanel
     * @brief 왼쪽 캔버스(오른쪽 클릭으로 노드 넣기, Delete 로 지우기)와 오른쪽 미리보기 · 값 · 문제 목록입니다.
     * @details 기반은 미리보기 패널이고 캔버스는 멤버다(언리얼 `FMaterialEditor` 가 미리보기 뷰포트와 `SGraphEditor` 를 함께 드는 것과 같다). 미리보기 기반은 씬 · 초점 · 닫기 · 저장 앞 되돌림까지
     *          수명을 쥐어 멤버로 내리면 그 수명을 손으로 옮겨야 하고, 그래프 문서 기반이 더하는 것은 캔버스 하나라 같은 캔버스(`EditorNodeGraph`)를 든다.
     *          그래프는 ViewModel 이 쥐어 오디오 그래프와 같은 길(`drawModelComments` · `syncModelLayout`)로 캔버스와 맞춘다.
     */
    class MaterialGraphPanel final : public EditorPreviewPanel
    {
    private:
        /** @brief 텍스처를 캔버스에 놓으면 만드는 노드 종류 이름입니다(언리얼 머티리얼 그래프의 Texture Sample). */
        static constexpr string_view kTextureSampleKindName = "TextureSample";
        /** @brief 미리보기의 세로 / 가로 비율입니다. */
        static constexpr float32 kPreviewAspect = 0.75f;
        /** @brief Custom 노드의 함수 본문 설정 이름과 그 여러 줄 칸의 줄 수입니다. */
        static constexpr string_view kCustomBodyValueName = "Body";
        static constexpr uint32      kCustomBodyLineCount = 8;

        /** @brief 형식의 핀 색 번호입니다. `any` 는 색 표 밖이라 글자색이다. */
        [[nodiscard]] static uint32 toPinColorIndex( MaterialGraphValueKind type )
        {
            const uint32 count  = static_cast<uint32>( type );
            const bool   bTyped = 1 <= count && count <= 4;
            return bTyped ? count - 1 : EditorNodeGraphRules::kWildcardPinType;
        }

    public:
        /** @brief 패널 id 입니다. */
        static constexpr const utf8* kPanelID = "materialgraph";

        MaterialGraphPanel();

        /** @brief 캔버스 컨텍스트를 놓은 뒤 미리보기를 닫습니다. */
        void shutdown() override;

    protected:
        string             captureDocumentText() const override { return _model.captureText(); }
        [[nodiscard]] bool applyDocumentText( string_view text ) override;
        void               populatePreviewScene( Scene& scene ) override;
        string_view        getPreviewModel() const override { return _model.getPreviewModel(); }
        void               setPreviewModel( string_view meshID ) override { _model.setPreviewModel( getPreviewScene(), meshID ); }
        bool               tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override;
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

    private:
        void drawToolbar();
        void drawCanvas( float32 canvasWidth );
        void drawCanvasNode( uint32 nodeIndex );
        /** @brief 지운 링크 · 노드를 모두 모은 뒤 모델이 지우게 합니다. */
        void applyCanvasDeletions();
        void drawSidePanel();
        /** @brief 고른 노드의 설정과 잇지 않은 핀의 값입니다. */
        void drawInspector();
        /** @brief 값 한 줄입니다. 형식에 맞는 위젯을 그리고 고쳤으면 모델에 넘깁니다. */
        void drawValueRow( uint32 nodeIndex, const utf8* pName, MaterialGraphValueKind type, string_view defaultText, bool bColor );
        void drawIssues();
        /** @brief 캔버스 프레임워크가 묻는 핀 정보입니다. float 출력은 어느 입력으로든 넓어져 와일드카드입니다. */
        [[nodiscard]] bool tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo );
        /** @brief 등록표에서 노드 종류 목록 · 에셋 놓기 표를 다시 짓습니다. */
        void rebuildKindMenu();
        /** @brief 노드 추가 팝업이 열릴 때 묻는 노드 종류 목록입니다. 번호는 `_listKind` 의 자리다. */
        void collectAddKinds( vector<EditorGraphNodeKind>& outListKind );

    private:
        ToolAssetLoadResult loadDocument( string_view path ) override;

    private:
        MaterialGraphViewModel               _model;
        EditorNodeGraph                      _nodeGraph;
        vector<const MaterialGraphNodeKind*> _listKind;          ///< 등록표의 종류(노드 메뉴). 번호가 메뉴의 `_kindID` 다
        vector<EditorGraphAssetNodeRule>     _listAssetNodeRule; ///< 캔버스에 놓은 에셋 → 노드 종류(텍스처 → 텍스처 노드)
        EditorGraphRemoval                   _removal;           ///< 이번 프레임에 캔버스가 지운 것
        uint32                               _kindGeneration;    ///< 메뉴를 지을 때의 등록표 빼기 세대
        uint64                               _issueGeneration;   ///< 캔버스에 넘긴 문제 목록의 모델 세대(모델은 1 부터라 0 이면 아직 안 넘겼다)
    };

    namespace ed = ax::NodeEditor;

    MaterialGraphPanel::MaterialGraphPanel()
        : EditorPreviewPanel{ EditorAssetType{ MaterialGraphDef::kAssetType }, EditorDocumentLoadPolicy::OnFocus }
        , _model{}
        , _nodeGraph{ &ed::SetCurrentEditor }
        , _listKind{}
        , _listAssetNodeRule{}
        , _removal{}
        , _kindGeneration{ 0 }
        , _issueGeneration{ 0 }
    {
        _model.setDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다(감사 E-16)
        _nodeGraph.setCommentsEnabled( true );
        // 색은 데이터(값의 형식)에만 쓴다 — float · float2 · float3 · float4 순서다.
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Graph", "FlowPin" ), SW_THEME_COLOR( "Graph", "Trigger" ), SW_THEME_COLOR( "Graph", "Operator" ), SW_THEME_COLOR( "Graph", "Actuator" ) } );
        rebuildKindMenu();
    }

    void MaterialGraphPanel::shutdown()
    {
        _nodeGraph.shutdown();
        EditorPreviewPanel::shutdown();
    }

    void MaterialGraphPanel::rebuildKindMenu()
    {
        _kindGeneration = MaterialGraphNodeRegistry::getRemovalGeneration();
        _listAssetNodeRule.clear();
        MaterialGraphNodeRegistry::collectKinds( _listKind );
        for ( uint32 kindIndex = 0; kindIndex < static_cast<uint32>( _listKind.size() ); ++kindIndex )
        {
            // 에셋 → 노드 종류 표(EditorGraphAssetNodeRule) — 텍스처는 샘플 노드로 놓인다.
            if ( string_view{ _listKind[kindIndex]->getName() } == kTextureSampleKindName )
            {
                for ( const utf8* const pExtension : MaterialViewModel::kArrTextureSlotExtension )
                {
                    _listAssetNodeRule.push_back( EditorGraphAssetNodeRule{ pExtension, kindIndex } );
                }
            }
        }
        // 등록표에 샘플 노드가 없으면 텍스처 놓기가 조용히 꺼진다 — 이름이 바뀐 것이니 멈춘다.
        SW_ASSERT( _listKind.empty() || _listAssetNodeRule.empty() == false );
    }

    void MaterialGraphPanel::collectAddKinds( vector<EditorGraphNodeKind>& outListKind )
    {
        outListKind.clear();
        for ( uint32 kindIndex = 0; kindIndex < static_cast<uint32>( _listKind.size() ); ++kindIndex )
        {
            outListKind.push_back( EditorGraphNodeKind{ _listKind[kindIndex]->getName(), _listKind[kindIndex]->getCategory(), kindIndex } );
        }
    }

    ToolAssetLoadResult MaterialGraphPanel::loadDocument( string_view path )
    {
        if ( path.empty() )
            return ToolAssetLoadResult::Missing;
        _model.reloadPackKinds(); // 문서를 열 때마다 다시 읽어 고친 선언 파일을 본다
        rebuildKindMenu();
        const ToolAssetLoadResult result = _model.loadDocument( path );
        if ( result == ToolAssetLoadResult::Loaded )
            _nodeGraph.requestContentFit();
        return result;
    }

    bool MaterialGraphPanel::applyDocumentText( string_view text )
    {
        if ( _model.restore( text ) == false )
            return false;
        _nodeGraph.requestContentFit(); // 되돌린 위치를 캔버스에 다시 넣는다
        return true;
    }

    bool MaterialGraphPanel::saveDocument( AssetWriter& writer )
    {
        return saveModelDocument( _model, writer );
    }

    void MaterialGraphPanel::populatePreviewScene( Scene& scene )
    {
        _model.populatePreview( scene );
        getPreviewViewport().frameSphere( float3{ 0.0f, 0.0f, 0.0f }, MaterialViewModel::kPreviewSphereRadius );
    }

    bool MaterialGraphPanel::tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = float3{ 0.0f, 0.0f, 0.0f };
        outRadius = MaterialViewModel::kPreviewSphereRadius;
        return true;
    }

    bool MaterialGraphPanel::tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo )
    {
        uint32 nodeIndex = 0;
        uint32 slot      = 0;
        bool   bInput    = false;
        if ( _model.tryDecodePin( pinID, nodeIndex, slot, bInput ) == false )
            return false;
        const MaterialGraphValueKind type    = bInput ? _model.getInputPins( nodeIndex )[slot]._type : _model.getOutputPins( nodeIndex )[slot]._type;
        const bool                   bWidens = bInput == false && type == MaterialGraphValueKind::Float;
        outInfo._type                        = bWidens ? EditorNodeGraphRules::kWildcardPinType : toPinColorIndex( type );
        outInfo._bInput                      = bInput;
        return true;
    }

    void MaterialGraphPanel::drawToolbar()
    {
        (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, kPanelID, SW_LOCKEY( "EditorMaterialGraph", "ReloadTip" ), EditorButtonKind::Icon );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Save, kPanelID, SW_LOCKEY( "EditorMaterialGraph", "SaveTip" ), EditorButtonKind::Icon ); // 막힌 까닭은 문제 목록과 로그가 알린다
    }

    void MaterialGraphPanel::drawCanvasNode( uint32 nodeIndex )
    {
        const MaterialGraphNodeDef& node   = _model.getGraph()._listNode[nodeIndex];
        const uint32                nodeID = _model.makeNodeID( nodeIndex );
        _nodeGraph.beginNode( nodeID );
        ImGui::TextUnformatted( node._name.c_str() );
        EditorThemeUtil::textMuted( node._kind.c_str() );
        {
            const ScopedEditorChrome            groupScope = EditorChrome::beginGroup();
            const vector<MaterialGraphPinInfo>& listInput  = _model.getInputPins( nodeIndex );
            for ( uint32 slot = 0; slot < static_cast<uint32>( listInput.size() ); ++slot )
            {
                _nodeGraph.beginPin( _model.makeInputPinID( nodeIndex, slot ), EditorPinKind::Input );
                _nodeGraph.drawPinIcon( toPinColorIndex( listInput[slot]._type ), node.findLink( listInput[slot]._name ) != nullptr );
                ImGui::SameLine();
                ImGui::TextUnformatted( listInput[slot]._name.c_str() );
                _nodeGraph.endPin();
            }
        }
        ImGui::SameLine();
        {
            const ScopedEditorChrome            groupScope = EditorChrome::beginGroup();
            const vector<MaterialGraphPinInfo>& listOutput = _model.getOutputPins( nodeIndex );
            for ( uint32 slot = 0; slot < static_cast<uint32>( listOutput.size() ); ++slot )
            {
                _nodeGraph.beginPin( _model.makeOutputPinID( nodeIndex, slot ), EditorPinKind::Output );
                ImGui::TextUnformatted( listOutput[slot]._name.c_str() );
                ImGui::SameLine();
                _nodeGraph.drawPinIcon( toPinColorIndex( listOutput[slot]._type ), true );
                _nodeGraph.endPin();
            }
        }
        _nodeGraph.endNode();

        if ( _nodeGraph.needsContentFit() || _model.isPlacingNode( nodeIndex ) )
            ed::SetNodePosition( EditorNodeGraphID::toNodeID( nodeID ), ImVec2( node._position._x, node._position._y ) );
    }

    void MaterialGraphPanel::applyCanvasDeletions()
    {
        _nodeGraph.collectRemovals( _removal );
        if ( EditorNodeGraph::removeComments( _model.editGraph()._listComment, _removal._listCommentID ) )
            _model.markCommentsEdited( EditorGraphCommentEdit::Delete );
        for ( const uint32 linkID : _removal._listLinkID )
        {
            (void)_model.disconnectInputPin( linkID ); // 같은 프레임에 지운 노드의 링크면 이미 없다
        }
        _model.removeNodes( _removal._listNodeID );
    }

    void MaterialGraphPanel::drawCanvas( float32 canvasWidth )
    {
        if ( _kindGeneration != MaterialGraphNodeRegistry::getRemovalGeneration() )
            rebuildKindMenu(); // 다른 소유자가 팩 종류를 내렸다 — 메뉴가 사라진 종류를 가리키지 않게 한다
        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##MaterialGraphCanvasRegion", EditorSize{ EditorWidth::measured( canvasWidth ), EditorHeight::inherit() }, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
        if ( _nodeGraph.beginCanvas( "MaterialGraphCanvas", EditorPaths::kMaterialGraphCanvasFileName, "materialGraph" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EditorMaterialGraph", "CanvasFailed" ) );
            return;
        }
        _model.beginCanvasFrame();
        _nodeGraph.drawModelComments( _model );

        const MaterialGraphDef& graph     = _model.getGraph();
        const uint32            nodeCount = static_cast<uint32>( graph._listNode.size() );
        for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
        {
            drawCanvasNode( nodeIndex );
        }
        // 링크는 받는 노드의 입력 목록을 그린 것이다(모델이 표로 든다). 링크 id 는 입력 핀 id 다(입력 핀 하나에 링크 하나).
        for ( const MaterialGraphCanvasLink& link : _model.getCanvasLinks() )
        {
            ed::Link( EditorNodeGraphID::toLinkID( link._inputPin ), EditorNodeGraphID::toPinID( link._outputPin ), EditorNodeGraphID::toPinID( link._inputPin ) );
        }

        // 캔버스는 넘겨받은 목록을 쥐므로 컴파일을 다시 센 때만 넘긴다.
        if ( _issueGeneration != _model.getCanvasIssueGeneration() )
        {
            _issueGeneration = _model.getCanvasIssueGeneration();
            _nodeGraph.setNodeIssues( _model.getCanvasIssues() );
        }
        _nodeGraph.drawNodeIssues();

        uint32 fromPin{ 0 };
        uint32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &MaterialGraphPanel::tryGetGraphPin, this ), fromPin, toPin ) )
            (void)_model.connectPins( fromPin, toPin ); // 고리는 그리지 않는다

        uint32 kindID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( SW_DELEGATE_METHOD( EditorNodeGraph::CollectNodeKindsDelegate, &MaterialGraphPanel::collectAddKinds, this ), kindID, canvasPosition ) )
            (void)_model.addNode( _listKind[kindID]->getName(), canvasPosition );
        string droppedAssetPath;
        if ( _nodeGraph.acceptAssetNodeDrop( _listAssetNodeRule, kindID, droppedAssetPath, canvasPosition ) )
            (void)_model.addAssetNode( _listKind[kindID]->getName(), canvasPosition, droppedAssetPath );

        applyCanvasDeletions();
        _nodeGraph.syncModelLayout( _model );
        _nodeGraph.finishCanvas( static_cast<uint32>( graph._listNode.size() ) );
    }

    void MaterialGraphPanel::drawValueRow( uint32 nodeIndex, const utf8* pName, MaterialGraphValueKind type, string_view defaultText, bool bColor )
    {
        const ScopedEditorID idScope( pName );
        const string         text  = _model.readValue( nodeIndex, pName, defaultText );
        uint32               count = 0; // 실수 칸이 아니면 0 — 글 칸으로 그린다
        switch ( type )
        {
            case MaterialGraphValueKind::Float:
                count = 1;
                break;
            case MaterialGraphValueKind::Float2:
                count = 2;
                break;
            case MaterialGraphValueKind::Float3:
                count = 3;
                break;
            case MaterialGraphValueKind::Float4:
                count = 4;
                break;
            case MaterialGraphValueKind::Any:
            case MaterialGraphValueKind::String:
            case MaterialGraphValueKind::Asset: // 모델이 경로로 보이고 정체성 참조로 적는다
            case MaterialGraphValueKind::Invalid:
                break;
        }
        float32    arrValue[4]{};
        const bool bRead      = count > 0 && MaterialPreviewInputs::parseValue( text, count, false, arrValue );
        const bool bColorEdit = bColor && count == 4;
        if ( bRead && EditorWidgets::drawFloatsRow( pName, SW_WIDGET_ID( "##value" ), arrValue, count, bColorEdit ) )
        {
            string written;
            MaterialViewModel::writeFloats( written, arrValue, count );
            _model.setValue( nodeIndex, pName, written );
        }
        if ( bRead == false )
        {
            // 글 칸: 이름 설정이거나, 형식대로 읽지 못한 값이다 — 0 으로 메우지 않고 원문을 보여 고치게 한다.
            string     edited   = text;
            const bool bCode    = string_view{ pName } == kCustomBodyValueName; // 함수 본문은 여러 줄 칸이다(언리얼 Custom 노드의 Code)
            const bool bChanged = bCode ? EditorWidgets::drawTextFieldMultiline( pName, edited, kCustomBodyLineCount ) : EditorWidgets::drawTextField( pName, edited );
            if ( bChanged )
                _model.setValue( nodeIndex, pName, edited );
        }
    }

    void MaterialGraphPanel::drawInspector()
    {
        const int32 selected = _model.getSelectedNode();
        if ( selected < 0 )
        {
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorMaterialGraph", "SelectNodeHint" ) );
            return;
        }
        const uint32                 nodeIndex = static_cast<uint32>( selected );
        const MaterialGraphNodeDef&  node      = _model.getGraph()._listNode[nodeIndex];
        const MaterialGraphNodeKind* pKind     = MaterialGraphNodeRegistry::find( node._kind );
        ImGui::SeparatorText( node._name.c_str() );
        if ( pKind == nullptr )
            return;
        const bool bColorParameter = pKind->getParameterPropertyType() == MaterialPropertyKind::Color;
        for ( uint32 index = 0; index < pKind->getSettingCount(); ++index )
        {
            const MaterialGraphSettingInfo& decl = pKind->getSetting( index );
            const string                    name{ decl._name };
            drawValueRow( nodeIndex, name.c_str(), decl._type, decl._default, bColorParameter );
        }
        const bool bTextureNode = pKind->getParameterPropertyType() == MaterialPropertyKind::Texture2D;
        const bool bSubgraph    = pKind->getRole() == MaterialGraphNodeRole::Subgraph || pKind->getRole() == MaterialGraphNodeRole::Layer; // 층도 그래프 파일을 가리킨다
        if ( bTextureNode || bSubgraph )
        {
            string     assetPath = bSubgraph ? node._subgraph.path() : node._texture.path();
            const bool bChanged  = EditorWidgets::drawAssetSlot( SW_LOCKEY( "EditorMaterialGraph", "AssetSlot" ), assetPath, bSubgraph ? MaterialGraphDef::kExtension.data() : MaterialViewModel::kTextureSlotExtensionList );
            if ( bChanged )
                _model.setAssetPath( nodeIndex, assetPath );
        }
        // 잇지 않은 입력 핀의 상수 — 언리얼 노드의 인라인 값과 같은 자리다. 핀은 노드의 것을 쓴다: Custom · CustomFunction 의 핀은 등록이 아니라 `Inputs` 값이 정한다.
        if ( pKind->getRole() == MaterialGraphNodeRole::Subgraph )
            return;
        const vector<MaterialGraphPinInfo> listPin = _model.getInputPins( nodeIndex ); // 사본 — 값을 고치면 모델이 핀 목록을 다시 짓는다
        for ( const MaterialGraphPinInfo& pin : listPin )
        {
            if ( node.findLink( pin._name ) != nullptr )
                continue;
            // `any` 핀은 float 로 시작한다. 기본값이 식이면(메시 UV 등) 글 칸이 그 식을 보인다.
            const MaterialGraphValueKind rowType = pin._type == MaterialGraphValueKind::Any ? MaterialGraphValueKind::Float : pin._type;
            drawValueRow( nodeIndex, pin._name.c_str(), rowType, pin._default.empty() ? string_view{ "0" } : string_view{ pin._default }, false );
        }
    }

    void MaterialGraphPanel::drawIssues()
    {
        if ( _model.isSubgraphDocument() )
        {
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorMaterialGraph", "SubgraphStatus" ) );
            return;
        }
        const vector<MaterialGraphIssue>& listIssue = _model.getIssues();
        if ( listIssue.empty() )
        {
            const optional<string> failure = _model.findPreviewCompileFailure();
            if ( failure.has_value() )
            {
                const ScopedEditorStyle errorText{
                    { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) }
                };
                ImGui::TextWrapped( "%s", failure->c_str() );
                return;
            }
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorMaterialGraph", "CompiledStatus" ) );
            return;
        }
        for ( const MaterialGraphIssue& issue : listIssue )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", issue._nodeName.c_str() );
            ImGui::TextWrapped( "%s", issue._message.c_str() );
        }
    }

    void MaterialGraphPanel::drawSidePanel()
    {
        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##MaterialGraphSide", EditorSize::inherit(), ImGuiChildFlags_Borders );
        const float32           width      = ImGui::GetContentRegionAvail().x;
        drawPreviewViewport( float2{ width, width * kPreviewAspect }, false ); // 기즈모가 없다
        drawInspector();
        ImGui::Separator();
        drawIssues();
    }

    void MaterialGraphPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        beginPreviewFrame();
        drawDocumentOpenBar( kPanelID );
        if ( getLoadedAssetPath().empty() || isDocumentLoadFailed() )
        {
            drawEmptyState( SW_LOCKEY( "EditorMaterialGraph", "NoGraph" ) );
            return;
        }
        drawToolbar();
        _model.refreshCompile( getLoadedAssetPath() );
        const float32 canvasWidth = ImGui::GetContentRegionAvail().x * EditorNodeGraph::kSplitCanvasWidthRatio;
        drawCanvas( canvasWidth );
        ImGui::SameLine();
        drawSidePanel();
        _model.refreshCompile( getLoadedAssetPath() ); // 이번 그리기의 편집을 미리보기가 바로 본다
        _model.refreshPreview( getPreviewScene(), getLoadedAssetPath() );
        _model.publishEdit(); // 이번 그리기의 편집을 모델이 정한 이름으로 알린다
    }

    SW_EDITOR_PANEL( MaterialGraphPanel, MaterialGraphPanel::kPanelID, EditorPanelCategory::Tool, MaterialGraph );
    SW_EDITOR_PANEL_OPEN_COMMAND( MaterialGraphOpen, "window.materialGraph", MaterialGraphPanel );
} // namespace sw::editor
