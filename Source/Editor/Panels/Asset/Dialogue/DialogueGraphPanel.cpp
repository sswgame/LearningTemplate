#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Panels/Asset/Dialogue/Model/DialogueGraphEditModel.h"
#include "Editor/Panels/Asset/Dialogue/Model/DialogueGraphPreviewViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorGraphDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorNodeGraphID.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/PropertyGrid/EditorPropertyGrid.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/Gameplay/Dialogue/DialogueCursor.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace sw::editor
{
    namespace
    {
        struct DialogueGraphPanelInternal
        {
            /** @brief 대사의 앞부분을 따옴표로 묶어 그립니다. */
            static void drawTextSummary( const string& text )
            {
                if ( text.empty() )
                    return;
                const size_t previewLength = DialogueGraphEditModel::computeBodyPreviewLength( text );
                if ( previewLength == text.size() )
                {
                    ImGui::TextDisabled( "\"%s\"", text.c_str() );
                    return;
                }
                StringBuilder<constant::buffer::kMax64> previewBuilder;
                previewBuilder.append( string_view{ text.data(), previewLength } );
                previewBuilder.append( "..." );
                ImGui::TextDisabled( "\"%s\"", previewBuilder.c_str() );
            }

            static void drawConditionSummary( const string& condition ) { ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "If", TextArgumentList().addText( "condition", condition.c_str() ) ).c_str() ); }

            static void drawActionSummary( const string& command ) { ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "Cmd", TextArgumentList().addText( "actionCommand", command.c_str() ) ).c_str() ); }
        };
    } // namespace

    /** @brief imgui-node-editor 로 만든 대화 · 퀘스트 노드 그래프 편집 패널입니다. */
    class DialogueGraphPanel : public EditorGraphDocumentPanel<DialogueGraphAsset>
    {
    private:
        // 링크 복사 도우미의 핀 번호는 `DialogueGraphAsset::encodeInputPin` 류를 바로 부른다. 오프셋 상수와 인코딩의 복사본을 여기 두지 않는다 —
        // 링크는 디스크에 저장되므로 한쪽만 바뀌면 대화가 조용히 엉뚱한 분기로 간다.
        static constexpr float32 kTextFieldLines = 6.0f; ///< 대사 칸 높이(줄 수)

        /** @brief 링크 양 끝의 노드 id 입니다(핀 번호에서 꺼낸다 — 해석의 원본은 `DialogueGraphAsset`). 복사 · 붙여 넣기가 쓴다. */
        static void getLinkEndpoints( const DialogueAssetLink& link, uint32& outFromNode, uint32& outToNode )
        {
            outFromNode = DialogueGraphAsset::decodePinNodeID( link._fromPin );
            outToNode   = DialogueGraphAsset::decodePinNodeID( link._toPin );
        }

        /** @brief 링크 양 끝을 새 노드 id 로 바꿉니다. 핀 오프셋(어느 출력 · 선택지인지)은 그대로 둔다. */
        static void remapLink( DialogueAssetLink& link, uint32 fromNode, uint32 toNode )
        {
            link._fromPin = DialogueGraphAsset::encodePin( fromNode, DialogueGraphAsset::decodePinOffset( link._fromPin ) );
            link._toPin   = DialogueGraphAsset::encodePin( toNode, DialogueGraphAsset::decodePinOffset( link._toPin ) );
        }

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "dialogue_graph";

        /** @brief 대화 그래프 도구를 생성합니다. */
        DialogueGraphPanel();
        /** @brief 노드 에디터 범위를 해제합니다. */
        ~DialogueGraphPanel() override = default;

    protected:
        // ------------------------------------------------------------------------------
        // 1) EditorPanel: 수명 주기와 UI 렌더링
        // ------------------------------------------------------------------------------
        /** @brief 대화 노드 그래프 UI 를 그립니다. */
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

        // ------------------------------------------------------------------------------
        // 2) 내부 처리 함수. 공통 뼈대는 EditorGraphDocumentPanel 에 있다
        // ------------------------------------------------------------------------------
        /** @brief 기본 샘플 노드를 구성합니다. */
        void ensureDefaults() override;

    private:
        /** @brief 노드 추가, 저장, 줌 등 그래프 툴바를 그립니다. */
        void drawGraphToolbar();
        /** @brief 노드 그래프 캔버스를 그립니다. */
        void drawGraphCanvas( float32 canvasWidth );
        /** @brief 노드 검색 팝업의 종류 표(더할 수 있는 종류)를 채웁니다. 팝업이 열린 프레임에만 불린다. */
        static void collectAddTypes( vector<EditorGraphNodeType>& outListType );
        /** @brief 노드를 캔버스에 그립니다. */
        void drawGraphNodes();
        /** @brief 노드 왼쪽의 입력 핀("-> In")을 그립니다. 입력이 있는 노드 종류가 함께 씁니다. */
        void drawInputPin( uint32 nodeID );
        /** @brief 출력 핀 하나를 그립니다. 핀 번호는 호출하는 쪽이 인코딩합니다. 다음, 선택지, 분기가 있습니다. */
        void drawOutputPin( uint32 pinID, const utf8* pLabel );
        /** @brief 캔버스의 링크 생성과 삭제 상호작용을 처리합니다. */
        void handleCanvasInteractions();
        /** @brief 핀 번호의 연결 정보를 구합니다. 들어오는 핀과 흐름 타입 하나입니다. 이 그래프의 핀이 아니면 false 입니다. */
        [[nodiscard]] bool tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const;
        /** @brief 핀에 링크가 닿아 있으면 true 입니다. 핀 원을 채울지 정할 때 씁니다. */
        bool isPinLinked( uint32 pinID ) const;
        /** @brief 들어오는 링크가 없는 노드를 캔버스에 문제로 넘깁니다. 시작 노드는 제외합니다. */
        void updateNodeIssues();
        /** @brief 선택한 노드의 상세 인스펙터를 그립니다. */
        void drawSelectedNodeInspector();
        /** @brief 그래프의 화자 목록(이름 고치기 · 더하기 · 빼기)을 그립니다. 노드는 화자를 id 로 가리키므로 이름을 바꿔도 줄이 끊기지 않는다. */
        void drawSpeakerList();

        using DialogueNode = NodeType;
        using DialogueLink = LinkType;

        /** @brief 그래프 문서를 새 값에 읽습니다(`EditorGraphDocumentPanel::readGraph`). */
        ReadResult readGraph( string_view path, DialogueGraphAsset& outStaged ) const override;
        /** @brief 새 문서의 미리보기와 고른 노드를 비웁니다. */
        void onGraphApplied( string_view path ) noexcept override;

        /** @brief 지정한 타입의 노드를 특성 테이블의 기본값으로 추가하고 그 id 를 반환합니다. */
        uint32 addNode( DialogueAssetNodeType type );
        /** @brief 노드 하나의 헤더, 핀, 본문 요약을 그립니다. 모양은 특성 테이블(`kArrDialogueNodeInfo`)이 정합니다. */
        void drawNodeBody( const DialogueNode& node );
        /** @brief 노드의 출력 핀을 그립니다(`DialogueGraphAsset::getOutputInfo`). 첫 핀은 @p bContinueLine 이면 입력 핀과 같은 줄에 놓는다. */
        void drawOutputPins( const DialogueNode& node, const DialogueOutputInfo& output, bool bContinueLine );
        /** @brief 본문 칸 하나를 노드 안에 요약하고 인스펙터에서 고치는 방법입니다. */
        struct BodyFieldView
        {
            string DialogueAssetNode::* _pField;
            void ( *_drawSummary )( const string& text );
            void ( DialogueGraphPanel::*_drawProperties )( DialogueNode& node );
        };
        /** @brief 본문 칸 @p pField 를 그리는 방법입니다. 본문이 없는 노드(nullptr)면 nullptr 입니다. */
        static const BodyFieldView* findBodyFieldView( string DialogueAssetNode::* pField );
        /** @brief 노드 종류의 본문 칸이 모두 @p arrView 에 있으면 true 입니다. */
        template <size_t N>
        static constexpr bool hasEveryBodyField( const BodyFieldView ( &arrView )[N] )
        {
            for ( const DialogueNodeInfo& info : kArrDialogueNodeInfo )
            {
                bool bFound = info._pBodyField == nullptr;
                for ( const BodyFieldView& view : arrView )
                {
                    bFound = bFound || view._pField == info._pBodyField;
                }
                if ( bFound == false )
                    return false;
            }
            return true;
        }
        void drawTextProperties( DialogueNode& node );
        void drawConditionProperties( DialogueNode& node );
        /** @brief 선택한 노드의 편집 항목을 그립니다. 어떤 항목을 보일지는 특성 테이블이 정합니다. */
        void drawNodeProperties( DialogueNode& node, const DialogueNodeInfo& info );
        /** @brief Action 노드의 동작 고르기와 등록된 칸을 그립니다. 칸을 고치면 글로 되돌려 노드에 씁니다. */
        void drawActionProperties( DialogueNode& node );
        /** @brief 칸 그리드가 고친 값을 노드의 글로 되돌립니다. */
        void onActionFieldEdited( const PropertyInfo& prop );
        /** @brief 미리보기 툴바를 그립니다. */
        void drawPreviewToolbar();

    private:
        uint32                        _selectedNodeID;
        DialogueGraphPreviewViewModel _preview;
        EditorPropertyGrid            _actionGrid;           ///< 고른 동작의 칸
        InstancedStruct               _actionProperties;     ///< 지금 그리는 노드의 칸 값
        string                        _actionPropertiesText; ///< `_actionProperties` 를 푼 글. 노드 글이 바뀌면 다시 푼다
        string                        _actionError;          ///< 글을 풀지 못한 까닭
        vector<string>                _listActionName;       ///< 고르기 목록
        const ActionEntry*            _pActionEntry;         ///< `_actionProperties` 의 등록 줄
        DialogueNode*                 _pActionTargetNode;    ///< 그리는 동안만 쓴다 — 칸을 고치면 이 노드의 명령을 모델 연산으로 고친다
        uint64                        _unreachableGraphKey;  ///< 캔버스에 넘긴 도달 판정을 셈한 노드 · 링크의 해시
        unordered_set<uint32>         _uniqueLinkedPin;      ///< 링크가 닿은 핀 번호(`drawGraphNodes` 가 프레임마다 다시 채운다 — 핀마다 링크 전체를 훑지 않는다)
        string                        _editBuffer;           ///< 글 칸이 고치는 사본(칸은 바꿀 수 있는 버퍼를 받는다). 한 번에 칸 하나만 쓰므로 하나를 대입해 저장 공간을 다시 쓴다
    };

    SW_EDITOR_PANEL( DialogueGraphPanel, DialogueGraphPanel::kPanelID, EditorPanelCategory::Tool, DialogueGraph );

    DialogueGraphPanel::DialogueGraphPanel()
        : EditorGraphDocumentPanel{ EditorAssetType{ DialogueGraphAsset::kAssetType }, "Move Dialogue Nodes", &ed::SetCurrentEditor }
        , _selectedNodeID{ 0 }
        , _preview{}
        , _actionGrid{}
        , _actionProperties{}
        , _actionPropertiesText{}
        , _actionError{}
        , _listActionName{}
        , _pActionEntry{ nullptr }
        , _pActionTargetNode{ nullptr }
        , _unreachableGraphKey{ 0 }
        , _uniqueLinkedPin{}
        , _editBuffer{}
    {
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Graph", "FlowPin" ) } ); // 흐름 핀 하나
    }

    void DialogueGraphPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();

        _preview.update( _graph, getLoadedAssetPath(), ImGui::GetIO().DeltaTime );

        drawGraphToolbar();

        // 노드를 선택하면 오른쪽에 인스펙터가 붙으므로 캔버스가 그만큼 좁아진다.
        const float32 availWidth  = ImGui::GetContentRegionAvail().x;
        const float32 canvasWidth = _selectedNodeID > 0 ? availWidth * EditorNodeGraph::kSplitCanvasWidthRatio : availWidth;
        drawGraphCanvas( canvasWidth );

        if ( _selectedNodeID > 0 )
        {
            ImGui::SameLine();
            drawSelectedNodeInspector();
        }
    }

    void DialogueGraphPanel::drawGraphToolbar()
    {
        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            // 노드 종류마다 단추 하나씩이던 줄을 메뉴 하나로(언리얼 · 유니티 그래프는 오른쪽 클릭 검색과 추가 메뉴 하나다 — 캔버스 검색도 같은 목록).
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "GraphAddNode" ), "AddNode" ) } ) )
                EditorInputGUI::openPopup( "##dialogueAddNode" );
            EditorAutomationTags::record( "dialogueGraph.addMenu" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDialogueGraph", "AddNodeTip" ) );
            if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##dialogueAddNode" ) )
            {
                for ( const DialogueAssetNodeType type : EnumRange<DialogueAssetNodeType>{} )
                {
                    const DialogueNodeInfo& info = kArrDialogueNodeInfo[type];
                    if ( info._bAddable == false )
                        continue;
                    if ( EditorWidgets::drawMenuItem( { info._pName } ) )
                    {
                        addNode( type );
                        DialogueGraphEditModel::commitNodeAdded( getDocumentEditRecorder() );
                    }
                    EditorAutomationTags::recordFormat( "dialogueGraph.add.%#", info._pName );
                }
            }
            ImGui::SameLine();
            EditorWidgets::drawToolbarSeparator();
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "dialogueGraph", SW_LOCKEY( "EditorDialogueGraph", "SaveTip" ) );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "dialogueGraph", SW_LOCKEY( "EditorDialogueGraph", "ReloadTip" ) );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "ResetDefault" ), SW_LOCKEY( "EditorDialogueGraph", "ResetDefaultTip" ) ) ) )
            {
                ensureDefaults();
                onGraphApplied( getLoadedAssetPath() ); // 그래프를 통째로 바꿨다 — 미리보기 커서 · 고른 노드 id 는 옛 그래프의 것이다
                _nodeGraph.requestContentFit();
                DialogueGraphEditModel::commitGraphReset( getDocumentEditRecorder() );
            }
            drawPreviewToolbar();

            ImGui::SameLine();
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "NodesLinks2", TextArgumentList().addInteger( "nodeCount", static_cast<int64>( _graph._listNode.size() ) ).addInteger( "linkCount", static_cast<int64>( _graph._listLink.size() ) ) ).c_str() );
        }
    }

    void DialogueGraphPanel::drawGraphCanvas( float32 canvasWidth )
    {
        editor::EditorChrome::SectionDesc canvasDesc{};
        canvasDesc._pID                = "DialogueCanvasRegion";
        canvasDesc._childSize          = EditorSize{ EditorWidth::measured( canvasWidth ), EditorHeight::inherit() };
        canvasDesc._flags              = editor::EditorSectionFlags::NoScrollbar | editor::EditorSectionFlags::NoScrollWithMouse;
        const ScopedEditorChild canvas = EditorChrome::beginSection( canvasDesc );

        if ( _nodeGraph.beginCanvas( "DialogueGraphCanvas", EditorPaths::kDialogueGraphCanvasFileName, "dialogueGraph" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EditorDialogueGraph", "ContextCreateFailed" ) );
            return;
        }

        drawGraphComments();
        drawGraphNodes();

        // 링크 렌더링
        for ( const DialogueLink& link : _graph._listLink )
        {
            ed::Link( EditorNodeGraphID::toLinkID( link._id ), EditorNodeGraphID::toPinID( link._fromPin ), EditorNodeGraphID::toPinID( link._toPin ) );
        }

        updateNodeIssues();
        _nodeGraph.drawNodeIssues();
        handleCanvasInteractions();
        // 선택 노드 추적
        uint32 selectedNodeID{ 0 };
        if ( _nodeGraph.tryGetSelectedNode( selectedNodeID ) && EditorNodeGraph::isCommentNode( selectedNodeID ) == false ) // 주석 상자는 인스펙터가 없다
            _selectedNodeID = selectedNodeID;

        _nodeGraph.applyContentFitIfNeeded();
        cacheNodeLayout();

        endGraphCanvas();
    }

    void DialogueGraphPanel::drawGraphNodes()
    {
        _uniqueLinkedPin.clear();
        for ( const DialogueLink& link : _graph._listLink )
        {
            _uniqueLinkedPin.insert( link._fromPin );
            _uniqueLinkedPin.insert( link._toPin );
        }
        // 노드 렌더링
        for ( DialogueNode& node : _graph._listNode )
        {
            const ed::NodeId nodeID = EditorNodeGraphID::toNodeID( node._id );
            _nodeGraph.beginNode( node._id );

            drawNodeBody( node );

            _nodeGraph.endNode();

            if ( _nodeGraph.needsContentFit() )
                ed::SetNodePosition( nodeID, ImVec2( node._position._x, node._position._y ) );
            applyNodePlacement( node._id );
        }
    }

    void DialogueGraphPanel::collectAddTypes( vector<EditorGraphNodeType>& outListType )
    {
        outListType.clear();
        for ( const DialogueAssetNodeType type : EnumRange<DialogueAssetNodeType>{} )
        {
            const DialogueNodeInfo& info = kArrDialogueNodeInfo[type];
            if ( info._bAddable )
                outListType.push_back( EditorGraphNodeType{ info._pName, "Dialogue", static_cast<uint32>( type ) } );
        }
    }

    void DialogueGraphPanel::handleCanvasInteractions()
    {
        // 새 링크. 방향(나가는 핀에서 들어오는 핀)과 타입 판정, 거절 표시는 프레임워크(`EditorNodeGraph::queryNewLink`)가 한다.
        uint32 fromPin{ 0 };
        uint32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &DialogueGraphPanel::tryGetGraphPin, this ), fromPin, toPin ) )
            DialogueGraphEditModel::linkPins( _graph, getDocumentEditRecorder(), computeNextLinkID(), fromPin, toPin );

        // 빈 곳을 오른쪽 클릭하면 노드 검색 팝업이 열린다. 고른 노드는 오른쪽 클릭한 위치에 놓는다. 종류 표는 팝업이 열린 프레임에만 짓는다.
        uint32 typeID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( SW_DELEGATE_FUNCTION( EditorNodeGraph::CollectNodeTypesDelegate, &DialogueGraphPanel::collectAddTypes ), typeID, canvasPosition ) )
        {
            placeNewNode( addNode( static_cast<DialogueAssetNodeType>( typeID ) ), canvasPosition );
            DialogueGraphEditModel::commitNodeAdded( getDocumentEditRecorder() );
        }

        // 복사 · 잘라내기 · 붙여 넣기 · 복제(Ctrl+C · X · V · D). 잘라내기는 지우기 요청을 내므로 지우기 처리보다 먼저다.
        processCanvasEditCommands( &getLinkEndpoints, &remapLink, "Paste Dialogue Nodes" );

        // 삭제 처리. 링크가 노드에 닿는지는 핀 번호를 해석해서 판단한다. 핀을 해석하는 원본은 `DialogueGraphAsset` 이다.
        // 핀을 해석하는 기준(`kPinScale`)은 `decodePinNodeID` 한 곳에만 있다. 여기서 직접 해석하면
        // 기준이 바뀔 때 노드를 지워도 그 링크가 남는다.
        processCanvasDeletions(
            []( const DialogueLink& link, uint32 nodeID )
        { return DialogueGraphAsset::decodePinNodeID( link._fromPin ) == nodeID || DialogueGraphAsset::decodePinNodeID( link._toPin ) == nodeID; },
            [this]( uint32 nodeID )
        {
            if ( _selectedNodeID == nodeID )
                _selectedNodeID = 0;
        },
            "Delete Dialogue Link", "Delete Dialogue Node" );
    }

    void DialogueGraphPanel::drawSelectedNodeInspector()
    {
        editor::EditorChrome::SectionDesc inspectorDesc{};
        inspectorDesc._pID                = "DialogueNodeInspector";
        inspectorDesc._flags              = editor::EditorSectionFlags::Border;
        const ScopedEditorChild inspector = EditorChrome::beginSection( inspectorDesc );

        DialogueNode* pSelectedNode = VectorUtil::findBy<&DialogueNode::_id>( _graph._listNode, _selectedNodeID );

        if ( pSelectedNode != nullptr )
        {
            const DialogueNodeInfo* const pInfo     = DialogueGraphAsset::findNodeInfo( pSelectedNode->_type );
            const utf8* const             pTypeName = pInfo != nullptr ? pInfo->_pName : "Unknown";
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Info" ) ), "%s", SW_LOCKEYFORMAT( "EdFormat", "Node", TextArgumentList().addInteger( "id", static_cast<int64>( pSelectedNode->_id ) ).addText( "type", pTypeName ) ).c_str() );
            ImGui::Separator();

            if ( pInfo != nullptr )
                drawNodeProperties( *pSelectedNode, *pInfo );
            ImGui::Separator();
        }
        drawSpeakerList();
    }

    void DialogueGraphPanel::drawSpeakerList()
    {
        ImGui::TextUnformatted( SW_LOCKEY( "EditorDialogueGraph", "Speakers" ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDialogueGraph", "SpeakersTip" ) );
        EditorVirtualList speakerList( static_cast<int32>( _graph._listSpeaker.size() ) ); // 화자 수는 저작이 정한다 — 보이는 줄만 그린다
        bool              bRemoved = false;
        while ( bRemoved == false && speakerList.step() )
        {
            for ( int32 speakerIndex = speakerList.getBegin(); speakerIndex < speakerList.getEnd(); ++speakerIndex )
            {
                const DialogueSpeaker& speaker = _graph._listSpeaker[static_cast<size_t>( speakerIndex )];
                const ScopedEditorID   idScope( static_cast<int32>( speaker._id ) );
                _editBuffer = speaker._name;
                if ( EditorWidgets::drawTextField( "##SpeakerName", _editBuffer ) )
                    (void)DialogueGraphEditModel::renameSpeaker( _graph, getDocumentEditRecorder(), speaker._id, _editBuffer );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDialogueGraph", "SpeakerNameTip" ) );
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, "X", SW_LOCKEY( "EditorDialogueGraph", "RemoveSpeakerTip" ) ) ) )
                {
                    DialogueGraphEditModel::removeSpeaker( _graph, getDocumentEditRecorder(), speaker._id );
                    bRemoved = true; // 목록이 줄었다 — 이 프레임은 여기서 멈춘다
                    break;
                }
            }
        }
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorDialogueGraph", "AddSpeaker" ) } ) )
            (void)DialogueGraphEditModel::addSpeaker( _graph, getDocumentEditRecorder(), DialogueGraphEditModel::kNewSpeakerName );
    }

    void DialogueGraphPanel::ensureDefaults()
    {
        DialogueGraphEditModel::makeDefaultGraph( _graph );
    }

    ReadResult DialogueGraphPanel::readGraph( string_view path, DialogueGraphAsset& outStaged ) const
    {
        return DialogueGraphEditModel::loadGraph( outStaged, path );
    }

    void DialogueGraphPanel::onGraphApplied( string_view /*path*/ ) noexcept
    {
        _preview.stop();
        _selectedNodeID = 0; // 앞 문서의 노드 id 라 새 그래프에서는 다른 노드이거나 없다
    }

    bool DialogueGraphPanel::saveDocument( AssetWriter& writer )
    {
        return DialogueGraphEditModel::saveGraph( writer, captureGraphData(), getLoadedAssetPath() );
    }

    void DialogueGraphPanel::drawPreviewToolbar()
    {
        ImGui::SameLine();
        EditorWidgets::drawToolbarSeparator();
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "PlayPreview" ), SW_LOCKEY( "EditorDialogueGraph", "PlayPreviewTip" ) ) ) )
            _preview.play( _graph, getLoadedAssetPath() );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "AdvancePreview" ), SW_LOCKEY( "EditorDialogueGraph", "AdvancePreviewTip" ) ) ) )
            _preview.step( _graph, getLoadedAssetPath(), DialogueStepInput{} );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "StopPreview" ), SW_LOCKEY( "EditorDialogueGraph", "StopPreviewTip" ) ) ) )
            _preview.stop();
        const uint32 previewNodeID = _preview.getNodeID();
        if ( previewNodeID <= 0 )
            return;

        ImGui::SameLine();
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "PreviewNode", TextArgumentList().addInteger( "previewNodeID", static_cast<int64>( previewNodeID ) ) ).c_str() );
        const DialogueAssetNode* pNode = _graph.findNode( previewNodeID );
        const DialogueNodeInfo*  pInfo = pNode != nullptr ? DialogueGraphAsset::findNodeInfo( pNode->_type ) : nullptr;
        if ( pInfo == nullptr )
            return;

        // 기다리는 노드만 사람이 선택한다. 선택한 값은 러너와 같은 `DialogueCursor::step` 의 입력이 된다.
        if ( pInfo->_flow == DialogueNodeFlow::WaitChoice )
        {
            for ( int32 choiceIndex = 0; choiceIndex < static_cast<int32>( pNode->_listChoice.size() ); ++choiceIndex )
            {
                fixed_string<constant::buffer::kMax64> label;
                formatstring( label, "Choice %#", choiceIndex );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, label.c_str() } ) ) // 선택지 수는 노드가 정한다 — 좁은 패널에서 뒤 단추가 창 밖에 놓이지 않게 줄을 바꾼다
                {
                    DialogueStepInput input{};
                    input._choiceIndex = choiceIndex;
                    _preview.step( _graph, getLoadedAssetPath(), input );
                }
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDialogueGraph", "PreviewChoiceTip" ) );
            }
        }
        if ( pInfo->_flow == DialogueNodeFlow::Condition )
        {
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "True" ) } ) )
            {
                DialogueStepInput input{};
                input._bConditionMet = true;
                _preview.step( _graph, getLoadedAssetPath(), input );
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDialogueGraph", "PreviewTrueTip" ) );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EdText", "False" ), SW_LOCKEY( "EditorDialogueGraph", "PreviewFalseTip" ) ) ) )
                _preview.step( _graph, getLoadedAssetPath(), DialogueStepInput{} );
        }
    }

    uint32 DialogueGraphPanel::addNode( DialogueAssetNodeType type )
    {
        _selectedNodeID = computeNextNodeID();
        DialogueGraphEditModel::addNode( _graph, type, _selectedNodeID );
        placeNewNode( _selectedNodeID, _graph._listNode.back()._position );
        return _selectedNodeID;
    }

    bool DialogueGraphPanel::tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        if ( _graph.findNode( DialogueGraphAsset::decodePinNodeID( pinID ) ) == nullptr )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = DialogueGraphAsset::decodePinOffset( pinID ) == DialogueGraphAsset::kPinOffsetIn;
        return true;
    }

    bool DialogueGraphPanel::isPinLinked( uint32 pinID ) const
    {
        return ContainerUtil::contains( _uniqueLinkedPin, pinID );
    }

    void DialogueGraphPanel::updateNodeIssues()
    {
        // 들어오는 핀이 없는 노드(시작)에서 링크를 따라 닿지 못하는 노드는 대화 중에 돌지 않는다.
        // 노드 종류 · 링크가 그대로면 판정도 그대로다. 캔버스가 지난 판정을 들고 있으니 프레임마다 목록 · 표를 다시 짓지 않는다.
        Hasher graphKey;
        graphKey.add( static_cast<uint32>( _graph._listNode.size() ) ).add( static_cast<uint32>( _graph._listLink.size() ) );
        for ( const DialogueNode& node : _graph._listNode )
        {
            graphKey.add( node._id ).add( node._type );
        }
        for ( const DialogueLink& link : _graph._listLink )
        {
            graphKey.add( link._fromPin ).add( link._toPin );
        }
        if ( graphKey.finish() == _unreachableGraphKey )
            return;
        _unreachableGraphKey = graphKey.finish();
        vector<uint32> listNode;
        vector<uint32> listStartNode;
        for ( const DialogueNode& node : _graph._listNode )
        {
            const DialogueNodeInfo* pInfo = DialogueGraphAsset::findNodeInfo( node._type );
            if ( pInfo == nullptr )
                continue; // 모르는 종류는 본문이 따로 알린다
            listNode.push_back( node._id );
            if ( pInfo->_bHasInputPin == false )
                listStartNode.push_back( node._id );
        }
        vector<EditorNodeGraphRules::GraphEdge> listEdge;
        listEdge.reserve( _graph._listLink.size() );
        for ( const DialogueLink& link : _graph._listLink )
        {
            listEdge.push_back( EditorNodeGraphRules::GraphEdge{ DialogueGraphAsset::decodePinNodeID( link._fromPin ), DialogueGraphAsset::decodePinNodeID( link._toPin ) } );
        }
        vector<EditorGraphNodeIssue> listIssue;
        EditorNodeGraphRules::collectUnreachableNodes( listNode, listStartNode, listEdge, listIssue );
        _nodeGraph.setNodeIssues( std::move( listIssue ) );
    }

    void DialogueGraphPanel::drawNodeBody( const DialogueNode& node )
    {
        const DialogueNodeInfo* pInfo = DialogueGraphAsset::findNodeInfo( node._type );
        if ( pInfo == nullptr )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "Unknown", TextArgumentList().addInteger( "type", static_cast<int64>( node._type ) ) ).c_str() );
            return;
        }

        const ImVec4           headerColor( pInfo->_color._x, pInfo->_color._y, pInfo->_color._z, pInfo->_color._w );
        const DialogueSpeaker* pSpeaker = pInfo->_bHasSpeaker ? _graph.findSpeaker( node._speaker ) : nullptr;
        if ( pInfo->_bHasSpeaker )
            ImGui::TextColored( headerColor, "[%s: %s]", pInfo->_pName, pSpeaker == nullptr ? SW_LOCKEY( "EditorDialogueGraph", "NoSpeaker" ) : pSpeaker->_name.c_str() );
        else
            ImGui::TextColored( headerColor, "[%s]", pInfo->_pName );

        if ( pInfo->_bHasInputPin )
            drawInputPin( node._id );

        const DialogueOutputInfo&  output         = DialogueGraphAsset::getOutputInfo( pInfo->_output );
        const BodyFieldView* const pBodyView      = findBodyFieldView( pInfo->_pBodyField );
        const bool                 bConditionFlow = pInfo->_flow == DialogueNodeFlow::Condition;
        // 조건 노드는 무엇을 보고 가르는지를 핀 위에 둔다(참 · 거짓 핀이 그 답이다). 선택지 노드는 선택지가 핀 글이라 질문을 요약하지 않는다.
        if ( node._type == DialogueAssetNodeType::Check )
            ImGui::TextDisabled( "d20 + %s >= %d", node._checkStat.isValid() ? node._checkStat.getName().c_str() : "0", node._checkDifficulty );
        if ( bConditionFlow && pBodyView != nullptr )
            pBodyView->_drawSummary( node.*pBodyView->_pField );
        drawOutputPins( node, output, pInfo->_bHasInputPin && bConditionFlow == false );
        const bool bSummaryBelow = bConditionFlow == false && output._bPinPerChoice == false && pBodyView != nullptr;
        if ( bSummaryBelow )
            pBodyView->_drawSummary( node.*pBodyView->_pField );
    }

    void DialogueGraphPanel::drawOutputPins( const DialogueNode& node, const DialogueOutputInfo& output, bool bContinueLine )
    {
        for ( const DialogueOutputPin& pin : output._listPin )
        {
            const uint32 pinID = DialogueGraphAsset::encodePin( node._id, pin._offset );
            if ( bContinueLine )
                ImGui::SameLine();
            if ( pin._bConditionAnswer )
            {
                _nodeGraph.beginPin( pinID, EditorPinType::Output );
                ImGui::TextColored( EditorColorUtil::toImVec4( pin._bWhenMet ? SW_THEME_COLOR( "Signal", "Success" ) : SW_THEME_COLOR( "Signal", "Error" ) ), "%s", pin._pLabel );
                _nodeGraph.endPin();
            }
            else
            {
                drawOutputPin( pinID, pin._pLabel );
            }
            bContinueLine = pin._bConditionAnswer; // 참 · 거짓은 한 줄에 나란히 둔다
        }
        if ( output._bPinPerChoice == false )
            return;
        // 선택지가 없으면 기본 출력 핀 하나를 보여 준다. 연결되지 않은 선택지는 기본 출력 핀으로 간다(`DialogueCursor::step`).
        if ( node._listChoice.empty() )
            drawOutputPin( DialogueGraphAsset::encodeOutputPin( node._id ), "Choice 0 ->" );
        for ( size_t choiceIndex = 0; choiceIndex < node._listChoice.size(); ++choiceIndex )
        {
            _nodeGraph.beginPin( DialogueGraphAsset::encodeChoicePin( node._id, static_cast<int32>( choiceIndex ) ), EditorPinType::Output );
            ImGui::Text( "#%zu: %s ->", choiceIndex + 1, node._listChoice[choiceIndex].c_str() );
            _nodeGraph.endPin();
        }
    }

    const DialogueGraphPanel::BodyFieldView* DialogueGraphPanel::findBodyFieldView( string DialogueAssetNode::* pField )
    {
        using Internal                            = DialogueGraphPanelInternal;
        static constexpr BodyFieldView kArrView[] = {
            {         &DialogueAssetNode::_text,      &Internal::drawTextSummary,      &DialogueGraphPanel::drawTextProperties},
            {    &DialogueAssetNode::_condition, &Internal::drawConditionSummary, &DialogueGraphPanel::drawConditionProperties},
            {&DialogueAssetNode::_actionCommand,    &Internal::drawActionSummary,    &DialogueGraphPanel::drawActionProperties},
        };
        static_assert( hasEveryBodyField( kArrView ), "every body field of kArrDialogueNodeInfo needs a row here" );
        for ( const BodyFieldView& view : kArrView )
        {
            if ( view._pField == pField )
                return &view;
        }
        return nullptr;
    }

    void DialogueGraphPanel::drawTextProperties( DialogueNode& node )
    {
        _editBuffer = node._text;                                   // 대사는 데이터 글이라 길이 상한이 없다 — 고정 버퍼면 긴 대사가 편집 한 번에 잘린다
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "Text" ) ); // 폭 전체 칸이라 이름표는 위에
        if ( EditorWidgets::inputTextMultiline( SW_WIDGET_ID( "##Text" ), _editBuffer, EditorSize{ EditorWidth::fill(), EditorHeight::lines( kTextFieldLines ) } ) )
            DialogueGraphEditModel::setNodeText( node, getDocumentEditRecorder(), _editBuffer );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDialogueGraph", "TextTip" ) );
    }

    void DialogueGraphPanel::drawConditionProperties( DialogueNode& node )
    {
        _editBuffer = node._condition;
        if ( EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Condition" ), "Condition" ), _editBuffer ) )
            DialogueGraphEditModel::setNodeCondition( node, getDocumentEditRecorder(), _editBuffer );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDialogueGraph", "ConditionTip" ) );
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorDialogueGraph", "ConditionExample" ) );
    }

    void DialogueGraphPanel::drawActionProperties( DialogueNode& node )
    {
        // 칸은 사본을 고치고 바뀐 프레임마다 모델 연산으로 넣는다 — 끄는 동안의 여러 알림은 문서 창의 상호작용 구간이 한 단계로 묶는다.
        _editBuffer = node._actionCommand;
        if ( EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Command" ), "Command" ), _editBuffer ) )
            DialogueGraphEditModel::setNodeActionCommand( node, getDocumentEditRecorder(), _editBuffer );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDialogueGraph", "CommandTip" ) );

        if ( _actionPropertiesText != node._actionCommand || _actionProperties.isValid() == false )
        {
            _actionPropertiesText = node._actionCommand;
            _actionError.clear();
            const expected<void> read = GameActionCall::tryReadProperties( node._actionCommand, _pActionEntry, _actionProperties );
            if ( read.has_value() == false )
            {
                _actionError  = StringUtil::toString( read.error() );
                _pActionEntry = nullptr;
            }
        }

        // 고르기 목록은 등록에서 온다 — 동작을 더하면 코드 한 줄로 여기에 나타난다.
        const string_view currentName = GameActionCall::getCallName( node._actionCommand );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##dialogue.action", _pActionEntry != nullptr ? _pActionEntry->_pName : "(pick an action)" ) )
        {
            _listActionName.clear();
            ActionRegistry::collectNames( _listActionName );
            for ( const string& name : _listActionName )
            {
                if ( EditorWidgets::drawSelectable( { name.c_str(), string_view{ name } == currentName } ) )
                    DialogueGraphEditModel::setNodeActionCommand( node, getDocumentEditRecorder(), name );
            }
        }
        if ( _pActionEntry == nullptr )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", _actionError.c_str() );
            return;
        }
        _pActionTargetNode = &node;
        EditorPropertyGridTarget target{};
        target._pInstance = _actionProperties.getInstance();
        target._pType     = _actionProperties.getType();
        target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &DialogueGraphPanel::onActionFieldEdited, this );
        _actionGrid.drawProperties( target, nullptr, {} );
        _pActionTargetNode = nullptr;
    }

    void DialogueGraphPanel::onActionFieldEdited( const PropertyInfo& /*prop*/ )
    {
        if ( _pActionTargetNode == nullptr || _pActionEntry == nullptr )
            return;
        DialogueGraphEditModel::setNodeActionCommand( *_pActionTargetNode, getDocumentEditRecorder(), GameActionCall::formatText( *_pActionEntry, _actionProperties ) );
        _actionPropertiesText = _pActionTargetNode->_actionCommand;
    }

    void DialogueGraphPanel::drawNodeProperties( DialogueNode& node, const DialogueNodeInfo& info )
    {
        if ( info._bHasSpeaker )
        {
            // 화자는 그래프 화자 목록의 id 다 — 이름 글을 적지 않고 목록에서 고른다(이름을 바꿔도 줄이 끊기지 않는다).
            const DialogueSpeaker* pCurrent = _graph.findSpeaker( node._speaker );
            const utf8*            pPreview = pCurrent != nullptr ? pCurrent->_name.c_str() : SW_LOCKEY( "EditorDialogueGraph", "NoSpeaker" );
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Speaker" ), "Speaker" ), pPreview ) )
            {
                if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EditorDialogueGraph", "NoSpeaker" ), node._speaker == kDialogueNoSpeaker } ) && node._speaker != kDialogueNoSpeaker )
                    DialogueGraphEditModel::setNodeSpeaker( node, getDocumentEditRecorder(), kDialogueNoSpeaker );
                for ( const DialogueSpeaker& speaker : _graph._listSpeaker )
                {
                    const ScopedEditorID idScope( static_cast<int32>( speaker._id ) );
                    if ( EditorWidgets::drawSelectable( { speaker._name.c_str(), node._speaker == speaker._id } ) && node._speaker != speaker._id )
                        DialogueGraphEditModel::setNodeSpeaker( node, getDocumentEditRecorder(), speaker._id );
                }
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDialogueGraph", "SpeakerTip" ) );
        }

        if ( const BodyFieldView* const pBodyView = findBodyFieldView( info._pBodyField ) )
            ( this->*pBodyView->_drawProperties )( node );

        if ( DialogueGraphAsset::getOutputInfo( info._output )._bPinPerChoice == false )
            return;

        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Choices", TextArgumentList().addInteger( "choiceCount", static_cast<int64>( node._listChoice.size() ) ) ).c_str() );
        for ( size_t choiceIndex = 0; choiceIndex < node._listChoice.size(); ++choiceIndex )
        {
            const ScopedEditorID idScope( static_cast<int32>( choiceIndex ) );
            _editBuffer = node._listChoice[choiceIndex];
            if ( EditorWidgets::drawTextField( "##Choice", _editBuffer ) )
                (void)DialogueGraphEditModel::setChoiceText( node, getDocumentEditRecorder(), choiceIndex, _editBuffer );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, "X", SW_LOCKEY( "EditorDialogueGraph", "RemoveChoiceTip" ) ) ) )
            {
                DialogueGraphEditModel::removeChoice( _graph, getDocumentEditRecorder(), node, choiceIndex );
                break;
            }
        }

        if ( EditorWidgets::drawButton( { EditorButtonType::Text, "+ Add Choice Option" } ) )
            DialogueGraphEditModel::addChoice( node, getDocumentEditRecorder(), "New choice option" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDialogueGraph", "AddChoiceTip" ) );
    }

    void DialogueGraphPanel::drawInputPin( uint32 nodeID )
    {
        const uint32 pinID = DialogueGraphAsset::encodeInputPin( nodeID );
        _nodeGraph.beginPin( pinID, EditorPinType::Input );
        _nodeGraph.drawPinIcon( 0, isPinLinked( pinID ) );
        ImGui::SameLine();
        ImGui::TextUnformatted( "In" );
        _nodeGraph.endPin();
    }

    void DialogueGraphPanel::drawOutputPin( uint32 pinID, const utf8* pLabel )
    {
        _nodeGraph.beginPin( pinID, EditorPinType::Output );
        ImGui::TextUnformatted( pLabel );
        ImGui::SameLine();
        _nodeGraph.drawPinIcon( 0, isPinLinked( pinID ) );
        _nodeGraph.endPin();
    }
} // namespace sw::editor
