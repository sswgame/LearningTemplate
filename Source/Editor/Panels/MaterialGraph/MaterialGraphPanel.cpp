#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"

#include "DevTools/Material/MaterialGraphDef.h"
#include "DevTools/Material/MaterialGraphNodeRegistry.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Widgets/EditorNodeGraphID.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorNodeGraphRules.h"
#include "Editor/Panels/Material/Model/MaterialPreviewInputs.h"
#include "Editor/Panels/Material/Model/MaterialViewModel.h"
#include "Editor/Panels/MaterialGraph/Model/MaterialGraphViewModel.h"

#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace sw::editor
{
    /**
     * @class MaterialGraphPanel
     * @brief 왼쪽 캔버스(오른쪽 클릭으로 노드 넣기, Delete 로 지우기)와 오른쪽 미리보기 · 값 · 문제 목록입니다.
     */
    class MaterialGraphPanel final : public EditorPreviewPanel
    {
    public:
        /** @brief 패널 id 입니다. */
        static constexpr const utf8* kPanelID = "materialgraph";

        MaterialGraphPanel();

        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

    protected:
        ToolAssetLoadResult loadDocument() override;
        string              captureDocumentText() const override { return _model.captureText(); }
        void                applyDocumentText( string_view text ) override;
        void                populatePreviewScene( Scene& scene ) override;
        bool                findPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override;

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
        [[nodiscard]] bool findGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo );
        /** @brief 등록표에서 노드 메뉴 · 에셋 놓기 표를 다시 짓습니다. */
        void rebuildKindMenu();

    private:
        MaterialGraphViewModel               _model;
        EditorNodeGraph                      _nodeGraph;
        vector<const MaterialGraphNodeKind*> _listKind;          ///< 등록표의 종류(노드 메뉴). 번호가 메뉴의 `_kindID` 다
        vector<EditorGraphNodeKind>          _listMenu;          ///< 노드 메뉴
        vector<EditorGraphAssetNodeRule>     _listAssetNodeRule; ///< 캔버스에 놓은 에셋 → 노드 종류(텍스처 → 텍스처 노드)
        EditorGraphRemoval                   _removal;           ///< 이번 프레임에 캔버스가 지운 것
        uint32                               _kindGeneration;    ///< 메뉴를 지을 때의 등록표 빼기 세대
    };

    namespace
    {
        struct MaterialGraphPanelInternal
        {
            /** @brief 캔버스가 차지하는 폭의 비율입니다(나머지는 미리보기 · 값). */
            static constexpr float32 kCanvasWidthRatio = 0.68f;
            /** @brief 텍스처 노드가 받는 원본 확장자입니다 — 값 칸의 에셋 슬롯과 캔버스에 놓기가 같은 거르개를 쓴다. */
            /** @brief 텍스처 칸에 놓을 수 있는 에셋입니다 — 쿠킹본과 원본 이미지(모델이 쿠킹본으로 푼다, `TextureImporter::resolveTextureAsset`). */
            static constexpr const utf8* kArrTextureAssetExtension[] = { ".dds", ".png" };
            static constexpr const utf8* kTextureAssetExtensions     = ".dds,.png";
            /** @brief 텍스처를 캔버스에 놓으면 만드는 노드 종류 이름입니다(언리얼 머티리얼 그래프의 Texture Sample). */
            static constexpr string_view kTextureSampleKindName = "TextureSample";
            /** @brief 미리보기의 세로 / 가로 비율입니다. */
            static constexpr float32 kPreviewAspect = 0.75f;
            /** @brief 미리보기 구의 맞춤 반지름입니다(머티리얼 창과 같다). */
            static constexpr float32 kPreviewRadius = 0.75f;

            /** @brief 형식의 핀 색 번호입니다. `any` 는 색 표 밖이라 글자색이다. */
            [[nodiscard]] static uint32 toPinColorIndex( MaterialGraphValueKind type )
            {
                const uint32 count  = static_cast<uint32>( type );
                const bool   bTyped = 1 <= count && count <= 4;
                return bTyped ? count - 1 : EditorNodeGraphRules::kWildcardPinType;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    namespace ed = ax::NodeEditor;

    MaterialGraphPanel::MaterialGraphPanel()
        : EditorPreviewPanel{ EditorAssetType{ MaterialGraphDef::kAssetType }, false }
        , _model{}
        , _nodeGraph{}
        , _listKind{}
        , _listMenu{}
        , _listAssetNodeRule{}
        , _removal{}
        , _kindGeneration{ 0 }
    {
        _model.bindDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다(감사 E-16)
        _nodeGraph.setCommentsEnabled( true );
        // 색은 데이터(값의 형식)에만 쓴다 — float · float2 · float3 · float4 순서다.
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Graph", "FlowPin" ), SW_THEME_COLOR( "Graph", "Trigger" ), SW_THEME_COLOR( "Graph", "Operator" ), SW_THEME_COLOR( "Graph", "Actuator" ) } );
        rebuildKindMenu();
    }

    void MaterialGraphPanel::rebuildKindMenu()
    {
        _kindGeneration = MaterialGraphNodeRegistry::getRemovalGeneration();
        _listMenu.clear();
        _listAssetNodeRule.clear();
        MaterialGraphNodeRegistry::collectKinds( _listKind );
        for ( uint32 kindIndex = 0; kindIndex < static_cast<uint32>( _listKind.size() ); ++kindIndex )
        {
            _listMenu.push_back( EditorGraphNodeKind{ _listKind[kindIndex]->getName(), _listKind[kindIndex]->getCategory(), kindIndex } );
            // 에셋 → 노드 종류 표(EditorGraphAssetNodeRule) — 텍스처는 샘플 노드로 놓인다.
            if ( string_view{ _listKind[kindIndex]->getName() } == MaterialGraphPanelInternal::kTextureSampleKindName )
            {
                for ( const utf8* const pExtension : MaterialGraphPanelInternal::kArrTextureAssetExtension )
                {
                    _listAssetNodeRule.push_back( EditorGraphAssetNodeRule{ pExtension, kindIndex } );
                }
            }
        }
        // 등록표에 샘플 노드가 없으면 텍스처 놓기가 조용히 꺼진다 — 이름이 바뀐 것이니 멈춘다.
        SW_ASSERT( _listKind.empty() || _listAssetNodeRule.empty() == false );
    }

    ToolAssetLoadResult MaterialGraphPanel::loadDocument()
    {
        const string path = acceptDocumentToLoad();
        if ( path.empty() )
            return ToolAssetLoadResult::Missing;
        _model.reloadPackKinds(); // 문서를 열 때마다 다시 읽어 고친 선언 파일을 본다
        rebuildKindMenu();
        const ToolAssetLoadResult result = _model.loadDocument( path );
        if ( result == ToolAssetLoadResult::Loaded )
            _nodeGraph.requestContentFit();
        return result;
    }

    void MaterialGraphPanel::applyDocumentText( string_view text )
    {
        _model.restore( text );
        _nodeGraph.requestContentFit(); // 되돌린 위치를 캔버스에 다시 넣는다
    }

    bool MaterialGraphPanel::saveDocument( AssetWriter& writer )
    {
        const optional<DiskPath> diskPath = getDocumentDiskPath();
        return diskPath.has_value() && _model.saveDocument( writer, *diskPath );
    }

    void MaterialGraphPanel::populatePreviewScene( Scene& scene )
    {
        _model.populatePreview( scene );
        getPreviewViewport().frameSphere( float3{ 0.0f, 0.0f, 0.0f }, MaterialGraphPanelInternal::kPreviewRadius );
    }

    bool MaterialGraphPanel::findPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = float3{ 0.0f, 0.0f, 0.0f };
        outRadius = MaterialGraphPanelInternal::kPreviewRadius;
        return true;
    }

    bool MaterialGraphPanel::findGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo )
    {
        uint32 nodeIndex = 0;
        uint32 slot      = 0;
        bool   bInput    = false;
        if ( _model.tryDecodePin( pinID, nodeIndex, slot, bInput ) == false )
            return false;
        const MaterialGraphValueKind type    = bInput ? _model.getInputPins( nodeIndex )[slot]._type : _model.getOutputPins( nodeIndex )[slot]._type;
        const bool                   bWidens = bInput == false && type == MaterialGraphValueKind::Float;
        outInfo._type                        = bWidens ? EditorNodeGraphRules::kWildcardPinType : MaterialGraphPanelInternal::toPinColorIndex( type );
        outInfo._bInput                      = bInput;
        return true;
    }

    void MaterialGraphPanel::drawToolbar()
    {
        (void)drawDocumentFileIconButton( EditorDocumentFileAction::Reload, kPanelID, SW_LOCKEY( "EditorMaterialGraph", "ReloadTip" ) );
        (void)drawDocumentFileIconButton( EditorDocumentFileAction::Save, kPanelID, SW_LOCKEY( "EditorMaterialGraph", "SaveTip" ) ); // 막힌 까닭은 문제 목록과 로그가 알린다
    }

    void MaterialGraphPanel::drawCanvasNode( uint32 nodeIndex )
    {
        const MaterialGraphNodeDef& node   = _model.getGraph()._listNode[nodeIndex];
        const uint32                nodeID = MaterialGraphViewModel::makeNodeID( nodeIndex );
        _nodeGraph.beginNode( nodeID );
        ImGui::TextUnformatted( node._name.c_str() );
        EditorThemeUtil::textMuted( node._kind.c_str() );
        {
            const EditorChromeScope             groupScope = EditorChrome::beginGroup();
            const vector<MaterialGraphPinInfo>& listInput  = _model.getInputPins( nodeIndex );
            for ( uint32 slot = 0; slot < static_cast<uint32>( listInput.size() ); ++slot )
            {
                _nodeGraph.beginPin( MaterialGraphViewModel::makeInputPinID( nodeIndex, slot ), EditorPinKind::Input );
                _nodeGraph.drawPinIcon( MaterialGraphPanelInternal::toPinColorIndex( listInput[slot]._type ), node.findLink( listInput[slot]._name ) != nullptr );
                ImGui::SameLine();
                ImGui::TextUnformatted( listInput[slot]._name.c_str() );
                _nodeGraph.endPin();
            }
        }
        ImGui::SameLine();
        {
            const EditorChromeScope             groupScope = EditorChrome::beginGroup();
            const vector<MaterialGraphPinInfo>& listOutput = _model.getOutputPins( nodeIndex );
            for ( uint32 slot = 0; slot < static_cast<uint32>( listOutput.size() ); ++slot )
            {
                _nodeGraph.beginPin( MaterialGraphViewModel::makeOutputPinID( nodeIndex, slot ), EditorPinKind::Output );
                ImGui::TextUnformatted( listOutput[slot]._name.c_str() );
                ImGui::SameLine();
                _nodeGraph.drawPinIcon( MaterialGraphPanelInternal::toPinColorIndex( listOutput[slot]._type ), true );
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
        const EditorChildScope childScope = EditorWidgets::beginChild( "##MaterialGraphCanvasRegion", ImVec2{ canvasWidth, 0.0f }, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
        if ( _nodeGraph.beginCanvas( "MaterialGraphCanvas", EditorPaths::kMaterialGraphCanvasFileName, "materialGraph" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EditorMaterialGraph", "CanvasFailed" ) );
            return;
        }
        ed::SetCurrentEditor( _nodeGraph.getContext() );
        _model.beginCanvasFrame();

        vector<GraphCommentBox>& listComment = _model.editGraph()._listComment;
        if ( _nodeGraph.drawComments( listComment, _nodeGraph.needsContentFit() ) )
            _model.markCommentsEdited( EditorGraphCommentEdit::Rename );
        if ( _nodeGraph.addRequestedComment( listComment ) )
            _model.markCommentsEdited( EditorGraphCommentEdit::Add );

        const MaterialGraphDef& graph     = _model.getGraph();
        const uint32            nodeCount = static_cast<uint32>( graph._listNode.size() );
        for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
        {
            drawCanvasNode( nodeIndex );
        }
        // 링크는 받는 노드의 입력 목록을 그린 것이다. 링크 id 는 입력 핀 id 다(입력 핀 하나에 링크 하나).
        for ( uint32 readerIndex = 0; readerIndex < nodeCount; ++readerIndex )
        {
            const vector<MaterialGraphPinInfo>& listInput = _model.getInputPins( readerIndex );
            for ( uint32 slot = 0; slot < static_cast<uint32>( listInput.size() ); ++slot )
            {
                const MaterialGraphLink* pLink = graph._listNode[readerIndex].findLink( listInput[slot]._name );
                const optional<uint32>   from  = pLink != nullptr ? graph.findNodeIndex( pLink->_fromNode ) : nullopt;
                if ( from.has_value() == false )
                    continue;
                const vector<MaterialGraphPinInfo>& listOutput = _model.getOutputPins( *from );
                for ( uint32 outputSlot = 0; outputSlot < static_cast<uint32>( listOutput.size() ); ++outputSlot )
                {
                    if ( listOutput[outputSlot]._name != pLink->_fromPin )
                        continue;
                    const uint32 inputPin = MaterialGraphViewModel::makeInputPinID( readerIndex, slot );
                    ed::Link( EditorNodeGraphID::toLinkID( inputPin ), EditorNodeGraphID::toPinID( MaterialGraphViewModel::makeOutputPinID( *from, outputSlot ) ), EditorNodeGraphID::toPinID( inputPin ) );
                }
            }
        }

        vector<EditorGraphNodeIssue> listIssue;
        for ( const MaterialGraphIssue& issue : _model.getIssues() )
        {
            // 하위 그래프 안의 문제(`바깥/안`)는 바깥 노드에 붙인다.
            const string_view      outerName{ string_view( issue._nodeName ).substr( 0, issue._nodeName.find( '/' ) ) };
            const optional<uint32> nodeIndex = graph.findNodeIndex( outerName );
            if ( nodeIndex.has_value() )
                listIssue.push_back( EditorGraphNodeIssue{ MaterialGraphViewModel::makeNodeID( *nodeIndex ), issue._message } );
        }
        _nodeGraph.setNodeIssues( std::move( listIssue ) );
        _nodeGraph.drawNodeIssues();

        uint32 fromPin{ 0 };
        uint32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &MaterialGraphPanel::findGraphPin, this ), fromPin, toPin ) )
            (void)_model.connectPins( fromPin, toPin ); // 고리는 그리지 않는다

        uint32 kindID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( _listMenu, kindID, canvasPosition ) )
            (void)_model.addNode( _listKind[kindID]->getName(), canvasPosition );
        string droppedAssetPath;
        if ( _nodeGraph.acceptAssetNodeDrop( _listAssetNodeRule, kindID, droppedAssetPath, canvasPosition ) )
            (void)_model.addAssetNode( _listKind[kindID]->getName(), canvasPosition, droppedAssetPath );

        applyCanvasDeletions();

        if ( _nodeGraph.needsContentFit() == false )
        {
            const uint32 movedNodeCount = static_cast<uint32>( graph._listNode.size() );
            for ( uint32 nodeIndex = 0; nodeIndex < movedNodeCount; ++nodeIndex )
            {
                float2 position{};
                if ( _nodeGraph.findDrawnNodePosition( MaterialGraphViewModel::makeNodeID( nodeIndex ), position ) )
                    _model.recordNodePosition( nodeIndex, position );
            }
            if ( _nodeGraph.syncCommentLayout( _model.editGraph()._listComment ) )
                _model.markCommentsEdited( EditorGraphCommentEdit::Move );
        }

        uint32 selectedNodeID{ 0 };
        if ( _nodeGraph.findSelectedNode( selectedNodeID ) )
            _model.selectNodeByID( selectedNodeID );

        _nodeGraph.finishCanvas( static_cast<uint32>( graph._listNode.size() ) );
        ed::SetCurrentEditor( nullptr );
    }

    void MaterialGraphPanel::drawValueRow( uint32 nodeIndex, const utf8* pName, MaterialGraphValueKind type, string_view defaultText, bool bColor )
    {
        const EditorIDScope idScope( pName );
        const string        text = _model.readValue( nodeIndex, pName, defaultText );
        float32             arrValue[4]{};
        bool                bRead    = false;
        bool                bChanged = false;
        uint32              count    = 0;
        switch ( type )
        {
            case MaterialGraphValueKind::Float:
            {
                float32 arrOne[1]{};
                bRead = MaterialPreviewInputs::parseFloats( text, arrOne );
                if ( bRead )
                {
                    EditorWidgets::drawPropertyRowLabel( pName );
                    arrValue[0] = arrOne[0];
                    bChanged    = EditorWidgets::dragFloat( SW_WIDGET_ID( "##value" ), arrValue, 0.01f );
                }
                count = 1;
                break;
            }
            case MaterialGraphValueKind::Float2:
            {
                float32 arrTwo[2]{};
                bRead = MaterialPreviewInputs::parseFloats( text, arrTwo );
                if ( bRead )
                {
                    EditorWidgets::drawPropertyRowLabel( pName );
                    arrValue[0] = arrTwo[0];
                    arrValue[1] = arrTwo[1];
                    bChanged    = EditorWidgets::dragFloat2( SW_WIDGET_ID( "##value" ), arrValue, 0.01f );
                }
                count = 2;
                break;
            }
            case MaterialGraphValueKind::Float3:
            {
                float32 arrThree[3]{};
                bRead = MaterialPreviewInputs::parseFloats( text, arrThree );
                if ( bRead )
                {
                    EditorWidgets::drawPropertyRowLabel( pName );
                    arrValue[0] = arrThree[0];
                    arrValue[1] = arrThree[1];
                    arrValue[2] = arrThree[2];
                    bChanged    = EditorWidgets::dragFloat3( SW_WIDGET_ID( "##value" ), arrValue, 0.01f );
                }
                count = 3;
                break;
            }
            case MaterialGraphValueKind::Float4:
            {
                bRead = MaterialPreviewInputs::parseFloats( text, arrValue );
                if ( bRead && bColor )
                {
                    Color color{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] };
                    bChanged = EditorWidgets::drawColorEdit( pName, color );
                    if ( bChanged )
                    {
                        arrValue[0] = color._r;
                        arrValue[1] = color._g;
                        arrValue[2] = color._b;
                        arrValue[3] = color._a;
                    }
                }
                else if ( bRead )
                {
                    EditorWidgets::drawPropertyRowLabel( pName );
                    bChanged = EditorWidgets::dragFloat4( SW_WIDGET_ID( "##value" ), arrValue, 0.01f );
                }
                count = 4;
                break;
            }
            case MaterialGraphValueKind::Any:
            case MaterialGraphValueKind::String:
            case MaterialGraphValueKind::Invalid:
                break;
        }
        if ( bChanged )
        {
            string written;
            MaterialViewModel::writeFloats( written, arrValue, count );
            _model.setValue( nodeIndex, pName, written );
        }
        if ( bRead == false )
        {
            // 글 칸: 이름 설정이거나, 형식대로 읽지 못한 값이다 — 0 으로 메우지 않고 원문을 보여 고치게 한다.
            string edited = text;
            if ( EditorWidgets::drawTextField( pName, edited ) )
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
            const MaterialGraphSettingDecl& decl = pKind->getSetting( index );
            const string                    name{ decl._name };
            drawValueRow( nodeIndex, name.c_str(), decl._type, decl._default, bColorParameter );
        }
        const bool bTextureNode = pKind->getParameterPropertyType() == MaterialPropertyKind::Texture2D;
        const bool bSubgraph    = pKind->getRole() == MaterialGraphNodeRole::Subgraph || pKind->getRole() == MaterialGraphNodeRole::Layer; // 층도 그래프 파일을 가리킨다
        if ( bTextureNode || bSubgraph )
        {
            string     assetPath = bSubgraph ? node._subgraph.path() : node._texture.path();
            const bool bChanged  = EditorWidgets::drawAssetSlot( SW_LOCKEY( "EditorMaterialGraph", "AssetSlot" ), assetPath, bSubgraph ? MaterialGraphDef::kExtension.data() : MaterialGraphPanelInternal::kTextureAssetExtensions );
            if ( bChanged )
                _model.setAssetPath( nodeIndex, assetPath );
        }
        // 잇지 않은 입력 핀의 상수 — 언리얼 노드의 인라인 값과 같은 자리다.
        for ( uint32 slot = 0; slot < pKind->getInputCount(); ++slot )
        {
            const MaterialGraphPinDecl& pin = pKind->getInput( slot );
            if ( node.findLink( pin._name ) != nullptr )
                continue;
            const string name{ pin._name };
            // `any` 핀은 float 로 시작한다. 기본값이 식이면(메시 UV 등) 글 칸이 그 식을 보인다.
            const MaterialGraphValueKind rowType = pin._type == MaterialGraphValueKind::Any ? MaterialGraphValueKind::Float : pin._type;
            drawValueRow( nodeIndex, name.c_str(), rowType, pin._default.empty() ? string_view{ "0" } : pin._default, false );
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
        const EditorChildScope childScope = EditorWidgets::beginChild( "##MaterialGraphSide", ImVec2{ 0.0f, 0.0f }, ImGuiChildFlags_Borders );
        const float32          width      = ImGui::GetContentRegionAvail().x;
        drawPreviewViewport( float2{ width, width * MaterialGraphPanelInternal::kPreviewAspect }, false ); // 기즈모가 없다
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
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorMaterialGraph", "NoGraph" ) );
            return;
        }
        drawToolbar();
        _model.refreshCompile( getLoadedAssetPath() );
        const float32 canvasWidth = ImGui::GetContentRegionAvail().x * MaterialGraphPanelInternal::kCanvasWidthRatio;
        drawCanvas( canvasWidth );
        ImGui::SameLine();
        drawSidePanel();
        _model.refreshCompile( getLoadedAssetPath() ); // 이번 그리기의 편집을 미리보기가 바로 본다
        _model.refreshPreview( getPreviewScene(), getLoadedAssetPath() );
        _model.publishEdit(); // 이번 그리기의 편집을 모델이 정한 이름으로 알린다
    }

    SW_EDITOR_PANEL( MaterialGraphPanel, MaterialGraphPanel::kPanelID, EditorPanelCategory::Tool, 1301 );
    SW_EDITOR_PANEL_OPEN_COMMAND( MaterialGraphOpen, "window.materialGraph", MaterialGraphPanel );
} // namespace sw::editor
