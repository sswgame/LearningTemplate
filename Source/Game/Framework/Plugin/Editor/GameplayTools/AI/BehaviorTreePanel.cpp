#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/BehaviorTreePanel.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorNodeGraphID.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorDisplayNameUtil.h"
#include "Editor/Common/Widgets/Model/EditorNodeGraphRules.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"

#include "Engine/Behavior/ActionRegistry.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Serialization/Compose/AssetComposer.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/BehaviorTreeLiveRunner.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace sw::editor
{
    namespace
    {
        struct BehaviorTreePanelInternal
        {
            static constexpr EditorPanelSize kInitialSize        = EditorPanelSize::ofText( 147.0f, 37.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr const utf8*     kCanvasID           = "BehaviorTreeCanvas";
            static constexpr string_view     kClipboardKind      = "BehaviorTree"; ///< 그래프 복사 버퍼의 종류 열쇠 — 다른 그래프에는 붙지 않는다
            static constexpr const utf8*     kCanvasSettingsFile = "BehaviorTreeCanvas.json";
            static constexpr float32         kSidePanelColumns   = 49.0f;  ///< 글자 칸 수
            static constexpr float32         kColumnSpacing      = 260.0f; ///< 깊이마다 오른쪽으로 벌리는 간격(캔버스 좌표)
            static constexpr float32         kRowSpacing         = 110.0f; ///< 잎 하나마다 아래로 벌리는 간격(캔버스 좌표)

            // 핀 번호 = 노드 번호 × 2 + (나가는 핀이면 1). 노드 하나에 들어오는 핀(부모 쪽)과 나가는 핀(자식 쪽)이 하나씩이다.
            static uint32 makeInputPin( uint32 nodeID ) { return nodeID * 2; }
            static uint32 makeOutputPin( uint32 nodeID ) { return nodeID * 2 + 1; }
            static uint32 decodeNode( uint32 pinID ) { return pinID / 2; }
            static bool   isOutputPin( uint32 pinID ) { return pinID % 2 == 1; }

            static ImVec4 getTypeColor( BehaviorNodeKind type )
            {
                if ( BehaviorTreeNames::isLeaf( type ) )
                    return EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) );
                if ( BehaviorTreeNames::isDecorator( type ) )
                    return EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "Accent" ) );
                return EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Info" ) );
            }

            static const utf8* getCategoryName( BehaviorNodeKind type )
            {
                if ( BehaviorTreeNames::isLeaf( type ) )
                    return "Leaf";
                if ( BehaviorTreeNames::isDecorator( type ) )
                    return "Decorator";
                return "Composite";
            }

            /** @brief 노드 종류의 열거자 목록입니다(선언 순서, 리플렉션 `ENUM()`). 열거형이 등록되지 않았으면 비어 있다. */
            static const vector<EnumeratorInfo>& getNodeKinds()
            {
                static const vector<EnumeratorInfo> s_listEmpty;
                const EnumInfo* const               pInfo = findEnumInfo<BehaviorNodeKind>();
                return pInfo != nullptr ? pInfo->_listEnumerator : s_listEmpty;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( BehaviorTreePanel, BehaviorTreePanel::kPanelID, EditorPanelCategory::Custom, 9320 );

    BehaviorTreePanel::BehaviorTreePanel()
        : EditorGraphDocumentPanelBase{ EditorAssetType{ EditorAssetTypeIDs::kData }, "Move Behavior Tree Nodes", &ed::SetCurrentEditor, EditorDocumentLoadPolicy::OnFocus,
                                        BehaviorTreePanelInternal::kInitialSize }
        , _model{}
        , _listIssue{}
        , _listPlacement{}
        , _listPreorder{}
        , _listTaskName{}
        , _grid{}
        , _statusText{}
        , _selectedID{ BehaviorTreeEditModel::kNoNode }
        , _bLayoutPending{ SW_TRUE }
        , _bSelectPending{ SW_FALSE }
        , _bGridEdited{ SW_FALSE }
    {
        _model.registerDocumentEditRecorder( getDocumentEditRecorder() );    // 문서 편집 알림은 모델이 낸다(감사 E-16)
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Base", "Text" ) } ); // 부모 → 자식 흐름 핀 하나
        _nodeGraph.setAutoLayout( true );                                    // 노드 자리는 트리 배치(layoutTree)가 정한다 — 정렬 메뉴를 감춘다(언리얼 BT 에디터도 자동 배치)
    }

    void BehaviorTreePanel::shutdown()
    {
        _nodeGraph.shutdown();
    }

    bool BehaviorTreePanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return StringUtil::endsWith( assetPath, BehaviorTreeAsset::kExtension );
    }

    ToolAssetLoadResult BehaviorTreePanel::loadDocument( string_view path )
    {
        // 읽지 못하면 열린 트리 · 고름이 그대로다(모델이 새 값에 읽고 다 읽었을 때만 넘겨받는다).
        const ToolAssetLoadResult result = _model.loadDocument( path );
        _statusText                      = _model.getStatus();
        if ( result == ToolAssetLoadResult::Malformed )
            return result;
        _selectedID     = BehaviorTreeEditModel::kNoNode;
        _bLayoutPending = SW_TRUE;
        _nodeGraph.requestContentFit();
        return result;
    }

    bool BehaviorTreePanel::saveDocument( AssetWriter& writer )
    {
        const string& path = getLoadedAssetPath();
        if ( path.empty() )
            return false;
        const auto diskPath = getDocumentDiskPath(); // 읽은 그 자리
        if ( diskPath.has_value() == false )
            return false; // 이유는 toDiskPath 가 남겼다
        _model.collectNodeIssues( _listIssue );
        if ( _listIssue.empty() == false )
            SW_LOG_WARNING_ID( "BehaviorTreePanel.SavingBehaviorTreeProblems", "Saving behavior tree '%#' with %# problems - the game will not load it until they are fixed", path.c_str(), _listIssue.size() );
        const expected<string> saveText = _model.makeSaveText(); // 변형(`_base`)은 부모와의 차이로 쓴다
        if ( saveText.has_value() == false )
        {
            _statusText = EditorDisplayNameUtil::makeStatusText( saveText.error() );
            SW_LOG_ERROR_ID( "BehaviorTreePanel.BehaviorTreeVariantNotSaved", "Behavior tree '%#' was not saved: %# (%#)", path.c_str(), saveText.error().message(), saveText.error().detail() );
            return false;
        }
        const string           completeText = _model.write(); // 차이(`_base`)면 부모와 같은 칸을 뺐다 — 펼친 글이 짝이다
        const AssetWriteResult saved        = writer.save( *diskPath, [&saveText, &completeText]( const AbsolutePath& writable )
               { return AssetComposer::saveText( writable, AssetSaveText::makeWithComplete( *saveText, completeText ) ); } );
        if ( saved == AssetWriteResult::Refused )
        {
            _statusText = "Not saved - the file is read-only or changed on disk";
            return false; // 문이 이미 알렸다
        }
        if ( saved == AssetWriteResult::Failed )
        {
            _statusText = "The file could not be written";
            SW_LOG_ERROR_ID( "BehaviorTreePanel.BehaviorTreeFileCould3", "Behavior tree file '%#' could not be written", diskPath->c_str() );
            return false;
        }
        _statusText = _listIssue.empty() ? "Saved" : "Saved with problems - the game will not load this tree";
        return true;
    }

    string BehaviorTreePanel::captureDocumentText() const
    {
        return _model.write();
    }

    bool BehaviorTreePanel::applyDocumentText( string_view text )
    {
        const string         baseID = _model.getBaseID(); // 되돌리기 글은 펼친 한 벌이다 — 문서의 부모는 그대로 둬야 저장이 차이로 쓴다
        const expected<void> parsed = _model.parse( text );
        if ( parsed.has_value() == false )
        {
            // 되돌리기 글은 이 창이 쓴 XML 이다. 읽지 못하면 결함이므로 알리고 지금 모델을 둔다.
            SW_LOG_WARNING_ID( "BehaviorTreePanel.BehaviorTreeUndoSnapshot", "Behavior tree undo snapshot could not be read: %# (%#)", parsed.error().message(), parsed.error().detail() );
            return false;
        }
        _model.setBaseID( baseID );
        _selectedID     = BehaviorTreeEditModel::kNoNode;
        _bLayoutPending = SW_TRUE;
        _nodeGraph.requestContentFit();
        return true;
    }

    void BehaviorTreePanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        drawToolbar();

        if ( getLoadedAssetPath().empty() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "OpenABehaviorTreeFileBtXmlWith" ) );
            return;
        }
        if ( isDocumentLoadFailed() )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "ThisFileCouldNot", TextArgumentList().addText( "statusText", _statusText.c_str() ) ).c_str() );
            return;
        }

        _model.collectNodeIssues( _listIssue );
        _model.collectPreorder( _listPreorder );
        drawCanvasArea();
        ImGui::SameLine();
        drawSidePanel();
    }

    void BehaviorTreePanel::drawToolbar()
    {
        if ( const EditorChromeScope toolbar = EditorChrome::beginToolbar( "##BehaviorTreeToolbar" ) )
        {
            drawDocumentOpenBar( "behaviorTree" );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "behaviorTree", nullptr );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "behaviorTree", nullptr );
            ImGui::SameLine();
            const bool bEditable = getLoadedAssetPath().empty() == false && isDocumentLoadFailed() == false;
            if ( bEditable )
            {
                if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##behaviorTree.add", "Add node..." ) )
                {
                    for ( const EnumeratorInfo& enumerator : BehaviorTreePanelInternal::getNodeKinds() )
                    {
                        const BehaviorNodeKind type = static_cast<BehaviorNodeKind>( enumerator._value );
                        if ( EditorWidgets::drawSelectable( { getEnumName( type ) } ) )
                            addNodeFromSelection( type ); // 거절하면 상태 줄이 이유를 알린다
                    }
                }
                EditorAutomationMarks::record( "behaviorTree.add" );
                ImGui::SameLine();
                const bool bHasSelection = _model.find( _selectedID ) != nullptr;
                const bool bMoveUp       = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "Up" ) } );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "Down" ) ) );
                const bool bMoveDown = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "Down" ) } );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "Delete" ) ) );
                const bool bDelete = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "Delete" ) } );
                if ( bHasSelection )
                {
                    if ( bMoveUp && _model.moveChild( _selectedID, -1 ) )
                        markStructureChanged();
                    if ( bMoveDown && _model.moveChild( _selectedID, 1 ) )
                        markStructureChanged();
                    if ( bDelete && _model.removeNode( _selectedID ) )
                    {
                        _selectedID = BehaviorTreeEditModel::kNoNode;
                        markStructureChanged();
                    }
                }
                ImGui::SameLine();
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "NodesProblems", TextArgumentList().addInteger( "nodeCount", static_cast<int64>( _model.getNodeCount() ) ).addInteger( "issueCount", static_cast<int64>( _listIssue.size() ) ) ).c_str() );
            }
            if ( _statusText.empty() == false )
            {
                ImGui::SameLine();
                ImGui::TextDisabled( "| %s", _statusText.c_str() );
            }
        }
    }

    void BehaviorTreePanel::drawCanvasArea()
    {
        const float32     sideWidth = EditorChrome::measureColumns( BehaviorTreePanelInternal::kSidePanelColumns );
        EditorSectionDesc canvasDesc{};
        canvasDesc._pID               = "BehaviorTreeCanvasRegion";
        canvasDesc._childSize         = EditorSize{ EditorWidth::measured( ImGui::GetContentRegionAvail().x - sideWidth - ImGui::GetStyle().ItemSpacing.x ), EditorHeight::inherit() };
        canvasDesc._flags             = EditorSectionFlags::NoScrollbar | EditorSectionFlags::NoScrollWithMouse;
        const EditorChildScope canvas = EditorChrome::beginSection( canvasDesc );

        string                    liveRunnerName;
        const BehaviorTreeRunner* pRunner = BehaviorTreeLiveRunner::findForFocusedSelection( getLoadedAssetPath(), liveRunnerName );
        if ( liveRunnerName.empty() == false )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "Live", TextArgumentList().addText( "liveRunnerName", liveRunnerName.c_str() ) ).c_str() );

        if ( beginGraphCanvas( BehaviorTreePanelInternal::kCanvasID, BehaviorTreePanelInternal::kCanvasSettingsFile, "behaviorTree" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "TheNodeEditorCouldNotBeCreated" ) );
            return;
        }

        for ( size_t index = 0; index < _listPreorder.size(); ++index )
        {
            const BehaviorTreeEditNode* pNode = _model.find( _listPreorder[index] );
            if ( pNode == nullptr )
                continue;
            const bool bActive = pRunner != nullptr && pRunner->isNodeActive( static_cast<int32>( index ) );
            drawNode( *pNode, bActive );
        }
        for ( const uint32 id : _listPreorder )
        {
            const BehaviorTreeEditNode* pNode = _model.find( id );
            if ( pNode == nullptr || pNode->_parent == BehaviorTreeEditModel::kNoNode )
                continue;
            ed::Link( EditorNodeGraphID::toLinkID( id ), EditorNodeGraphID::toPinID( BehaviorTreePanelInternal::makeOutputPin( pNode->_parent ) ), EditorNodeGraphID::toPinID( BehaviorTreePanelInternal::makeInputPin( id ) ) );
        }

        if ( _bLayoutPending )
        {
            layoutTree();
            for ( const Placement& placement : _listPlacement )
            {
                ed::SetNodePosition( EditorNodeGraphID::toNodeID( placement._id ), ImVec2{ placement._position._x, placement._position._y } );
            }
            _bLayoutPending = SW_FALSE;
            _nodeGraph.requestContentFit();
        }
        if ( _bSelectPending )
        {
            ed::SelectNode( EditorNodeGraphID::toNodeID( _selectedID ), false );
            _bSelectPending = SW_FALSE;
        }

        vector<EditorGraphNodeIssue> listNodeIssue;
        for ( const EditorGraphNodeIssue& issue : _listIssue )
        {
            if ( issue._nodeID != 0 ) // 0 은 트리 전체의 문제라 노드 위에 그리지 않는다
                listNodeIssue.push_back( issue );
        }
        _nodeGraph.setNodeIssues( std::move( listNodeIssue ) );
        _nodeGraph.drawNodeIssues();

        handleCanvasInteractions();

        if ( _nodeGraph.findSelectedNode( _selectedID ) == false )
            _selectedID = BehaviorTreeEditModel::kNoNode;

        finishGraphCanvas( _model.getNodeCount() );
    }

    void BehaviorTreePanel::drawNode( const BehaviorTreeEditNode& node, bool bActive )
    {
        using Internal = BehaviorTreePanelInternal;
        _nodeGraph.beginNode( node._id );
        if ( node._parent != BehaviorTreeEditModel::kNoNode )
        {
            _nodeGraph.beginPin( Internal::makeInputPin( node._id ), EditorPinKind::Input );
            _nodeGraph.drawPinIcon( 0, true );
            _nodeGraph.endPin();
            ImGui::SameLine();
        }
        ImGui::TextColored( Internal::getTypeColor( node._type ), "%s", getEnumName( node._type ) );
        const string display = _model.makeDisplayName( node._id );
        if ( display != getEnumName( node._type ) )
            ImGui::TextUnformatted( display.c_str() );
        // 캔버스의 한 줄 요약. 칸은 종류의 스키마 값에 있다.
        const BehaviorConditionDecoratorParams* pDecorator = node._params.find<BehaviorConditionDecoratorParams>();
        if ( pDecorator != nullptr )
        {
            ImGui::TextDisabled( "%s", pDecorator->_test.c_str() );
        }
        else
        {
            const BehaviorConditionParams* pCondition = node._params.find<BehaviorConditionParams>();
            if ( pCondition != nullptr )
            {
                ImGui::TextDisabled( "%s", pCondition->_test.c_str() );
            }
            else
            {
                const BehaviorTimedParams* pTimed = node._params.find<BehaviorTimedParams>();
                if ( pTimed != nullptr )
                {
                    ImGui::TextDisabled( "%.2f s", pTimed->_durationSeconds.toSeconds() );
                }
                else
                {
                    const BehaviorRepeatParams* pRepeat = node._params.find<BehaviorRepeatParams>();
                    if ( pRepeat != nullptr )
                    {
                        ImGui::TextDisabled( "x%d", pRepeat->_count );
                    }
                    else
                    {
                        const BehaviorMoveToParams* pMove = node._params.find<BehaviorMoveToParams>();
                        if ( pMove != nullptr )
                        {
                            ImGui::TextDisabled( "-> %s", pMove->_key.c_str() );
                        }
                        else
                        {
                            const BehaviorSubTreeParams* pSubTree = node._params.find<BehaviorSubTreeParams>();
                            if ( pSubTree != nullptr )
                                ImGui::TextDisabled( "%s", pSubTree->_tree.empty() ? pSubTree->_slot.c_str() : pSubTree->_tree.c_str() );
                        }
                    }
                }
            }
        }
        if ( bActive )
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "running" );
        if ( BehaviorTreeNames::isLeaf( node._type ) == false )
        {
            _nodeGraph.beginPin( Internal::makeOutputPin( node._id ), EditorPinKind::Output );
            ImGui::TextUnformatted( "children" );
            ImGui::SameLine();
            _nodeGraph.drawPinIcon( 0, node._listChild.empty() == false );
            _nodeGraph.endPin();
        }
        _nodeGraph.endNode();
    }

    bool BehaviorTreePanel::findGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        const BehaviorTreeEditNode* pNode = _model.find( BehaviorTreePanelInternal::decodeNode( pinID ) );
        if ( pNode == nullptr )
            return false;
        const bool bOutput = BehaviorTreePanelInternal::isOutputPin( pinID );
        if ( bOutput && BehaviorTreeNames::isLeaf( pNode->_type ) )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = bOutput == false;
        return true;
    }

    void BehaviorTreePanel::handleCanvasInteractions()
    {
        // 새 링크 = 부모 바꾸기. 방향(나가는 핀에서 들어오는 핀)과 타입 판정, 거절 표시는 프레임워크(`EditorNodeGraph::queryNewLink`)가 한다.
        uint32 fromPin{ 0 };
        uint32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &BehaviorTreePanel::findGraphPin, this ), fromPin, toPin ) )
        {
            const uint32 parentID = BehaviorTreePanelInternal::decodeNode( fromPin );
            const uint32 childID  = BehaviorTreePanelInternal::decodeNode( toPin );
            if ( _model.reparent( childID, parentID ) )
                markStructureChanged();
            else
                _statusText = "That link is not allowed (the root cannot move; a leaf or a full decorator cannot take a child; no loops)";
        }

        // 빈 곳을 오른쪽 클릭하면 노드 검색 팝업이 열린다. 고른 노드는 선택한 노드의 맨 뒤 자식(트리가 비었으면 루트)이다.
        vector<EditorGraphNodeKind> listKind;
        for ( const EnumeratorInfo& enumerator : BehaviorTreePanelInternal::getNodeKinds() )
        {
            const BehaviorNodeKind type = static_cast<BehaviorNodeKind>( enumerator._value );
            listKind.push_back( EditorGraphNodeKind{ getEnumName( type ), BehaviorTreePanelInternal::getCategoryName( type ), static_cast<uint32>( enumerator._value ) } );
        }
        uint32 kindID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( listKind, kindID, canvasPosition ) )
            addNodeFromSelection( static_cast<BehaviorNodeKind>( kindID ) ); // 거절하면 상태 줄이 이유를 알린다

        handleEditCommands(); // 잘라내기가 지우므로 아래 지우기 처리보다 먼저

        // 삭제: 노드는 그 아래까지 지우고, 링크만 지우는 것은 거절한다(링크를 끊으면 루트가 둘이 된다 - 노드를 지우거나 다른 부모로 이어 옮긴다).
        EditorGraphRemoval removal;
        _nodeGraph.collectRemovals( removal, EditorGraphLinkRemoval::Reject );
        if ( removal._rejectedLinkCount > 0 )
            _statusText = "Links cannot be deleted - delete the node or link it to another parent";
        for ( const uint32 nodeID : removal._listNodeID )
        {
            if ( _model.removeNode( nodeID ) )
            {
                _selectedID = BehaviorTreeEditModel::kNoNode;
                markStructureChanged();
            }
        }
    }

    void BehaviorTreePanel::attachPastedSubtree( const expected<uint32>& newID )
    {
        if ( newID.has_value() == false )
        {
            _statusText = EditorDisplayNameUtil::makeStatusText( newID.error() );
            return;
        }
        _selectedID     = *newID;
        _bSelectPending = SW_TRUE;
        markStructureChanged();
    }

    void BehaviorTreePanel::handleEditCommands()
    {
        // 트리는 루트가 하나라 한 번에 하위 트리 하나만 다룬다(여럿 골랐으면 첫 노드). 노드 자리는 트리 배치가 정하므로 조각에 자리가 없다.
        // 붙여 넣기는 고른 노드의 맨 뒤 자식으로, 복제는 원본 옆 형제로 넣는다.
        struct ClipboardPolicy
        {
            struct Fragment
            {
                uint32 _sourceID{ BehaviorTreeEditModel::kNoNode }; ///< 복사한 하위 트리의 뿌리(복사 버퍼에서 읽은 조각은 없다)
                string _text{};                                     ///< 하위 트리 XML
            };

            BehaviorTreePanel& _panel;

            bool copyFragment( vector<uint32>& inoutListNodeID, Fragment& outFragment ) const
            {
                const uint32 targetID = inoutListNodeID.empty() ? BehaviorTreeEditModel::kNoNode : inoutListNodeID.front();
                inoutListNodeID.clear();
                if ( _panel._model.find( targetID ) == nullptr )
                    return false;
                inoutListNodeID.push_back( targetID );
                outFragment._sourceID = targetID;
                outFragment._text     = _panel._model.writeSubtree( targetID );
                return true;
            }
            string writeFragment( const Fragment& fragment ) const { return fragment._text; }
            bool   readFragment( string_view text, Fragment& outFragment ) const
            {
                outFragment._text = string{ text }; // 읽기는 pasteSubtree 가 한다(못 읽으면 상태 줄이 이유를 알린다)
                return true;
            }
            void collectFragmentPositions( const Fragment& /*fragment*/, vector<float2>& /*outListPosition*/ ) const {}
            void insertFragment( Fragment&& fragment, EditorGraphEditCommand command, const float2& /*offset*/ )
            {
                if ( command == EditorGraphEditCommand::Duplicate )
                {
                    _panel.attachPastedSubtree( _panel._model.duplicateSubtree( fragment._sourceID ) );
                    return;
                }
                const uint32 parentID = _panel._model.getRootID() == BehaviorTreeEditModel::kNoNode ? BehaviorTreeEditModel::kNoNode : _panel._selectedID;
                if ( parentID == BehaviorTreeEditModel::kNoNode && _panel._model.getRootID() != BehaviorTreeEditModel::kNoNode )
                {
                    _panel._statusText = "Select the parent node first";
                    return;
                }
                _panel.attachPastedSubtree( _panel._model.pasteSubtree( parentID, fragment._text, constant::invalid_index::kInt32 ) );
            }
        };
        ClipboardPolicy policy{ *this };

        // 노드 오른쪽 클릭 메뉴(복제 · 지우기) — 애니메이션 그래프 창과 같은 항목이다.
        ed::NodeId contextNode{};
        uint32     duplicateID = BehaviorTreeEditModel::kNoNode;
        ed::Suspend();
        if ( ed::ShowNodeContextMenu( &contextNode ) )
        {
            _selectedID = static_cast<uint32>( contextNode.Get() );
            EditorInputGUI::openPopup( "BehaviorNodeContext" );
        }
        if ( const EditorPopupScope popupScope = EditorInputGUI::beginPopup( "BehaviorNodeContext" ) )
        {
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdPlugin", "Duplicate" ) } ) )
                duplicateID = _selectedID;
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdPlugin", "Delete" ) } ) )
                _nodeGraph.requestNodeDeletion( _selectedID );
        }
        ed::Resume();
        if ( duplicateID != BehaviorTreeEditModel::kNoNode )
            EditorNodeGraphRules::duplicateNodes( policy, vector<uint32>{ duplicateID } );

        // 잘라내기의 지우기는 아래 지우기 처리가 같은 프레임에 받는다.
        _nodeGraph.processEditCommands( BehaviorTreePanelInternal::kClipboardKind, policy );
    }

    void BehaviorTreePanel::addNodeFromSelection( BehaviorNodeKind type )
    {
        uint32 parentID = _selectedID;
        if ( _model.getRootID() == BehaviorTreeEditModel::kNoNode )
        {
            parentID = BehaviorTreeEditModel::kNoNode;
        }
        else if ( _model.find( parentID ) == nullptr )
        {
            _statusText = "Select the parent node first";
            return;
        }
        const expected<uint32> id = _model.addNode( parentID, type );
        if ( id.has_value() == false )
        {
            _statusText = "That node cannot take a child here (a leaf, a decorator that already has one, or the depth limit)";
            return;
        }
        _selectedID     = *id;
        _bSelectPending = SW_TRUE;
        markStructureChanged();
    }

    void BehaviorTreePanel::markStructureChanged()
    {
        // 알림 · 되돌리기 이름은 연산을 한 모델이 냈다(감사 E-16) — 창은 배치와 상태 줄만 맞춘다
        _bLayoutPending = SW_TRUE;
        _statusText.clear();
    }

    float32 BehaviorTreePanel::layoutNode( uint32 id, uint32 depth, float32& inoutNextRow )
    {
        const BehaviorTreeEditNode* pNode = _model.find( id );
        if ( pNode == nullptr )
            return 0.0f;
        float32 row = 0.0f;
        if ( pNode->_listChild.empty() )
        {
            row = inoutNextRow;
            inoutNextRow += 1.0f;
        }
        else
        {
            const vector<uint32> listChild = pNode->_listChild; // 재귀 안에서 모델은 바뀌지 않지만 참조를 오래 쥐지 않는다
            float32              firstRow  = 0.0f;
            float32              lastRow   = 0.0f;
            for ( size_t index = 0; index < listChild.size(); ++index )
            {
                const float32 childRow = layoutNode( listChild[index], depth + 1, inoutNextRow );
                if ( index == 0 )
                    firstRow = childRow;
                lastRow = childRow;
            }
            row = ( firstRow + lastRow ) * 0.5f;
        }
        Placement placement;
        placement._id       = id;
        placement._position = float2{ static_cast<float32>( depth ) * BehaviorTreePanelInternal::kColumnSpacing, row * BehaviorTreePanelInternal::kRowSpacing };
        _listPlacement.push_back( placement );
        return row;
    }

    void BehaviorTreePanel::layoutTree()
    {
        _listPlacement.clear();
        if ( _model.getRootID() == BehaviorTreeEditModel::kNoNode )
            return;
        float32 nextRow = 0.0f;
        (void)layoutNode( _model.getRootID(), 0, nextRow ); // 반환은 부모 줄 계산용이라 루트에서는 쓸 곳이 없다
    }

    void BehaviorTreePanel::drawSidePanel()
    {
        EditorSectionDesc sideDesc{};
        sideDesc._pID                = "BehaviorTreeSide";
        sideDesc._flags              = EditorSectionFlags::Border;
        const EditorChildScope side  = EditorChrome::beginSection( sideDesc );
        BehaviorTreeEditNode*  pNode = _model.find( _selectedID );
        if ( pNode != nullptr )
            drawInspector( *pNode );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "SelectANodeToEditItRightClick" ) );
        ImGui::Separator();
        drawIssueList();
    }

    void BehaviorTreePanel::drawInspector( BehaviorTreeEditNode& node )
    {
        using Internal = BehaviorTreePanelInternal;
        ImGui::TextColored( Internal::getTypeColor( node._type ), "%s", getEnumName( node._type ) );
        // 칸은 사본을 고치고 바뀌면 모델 연산이 쓴다 — 되돌리기 이름 · 알림은 모델이 정한다(감사 E-16)
        bool   bEdited = false;
        string name    = node._name;
        ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "Name" ) );
        if ( EditorWidgets::drawTextField( "##behaviorTree.name", name, EditorWidth::fill() ) )
            bEdited = _model.setNodeName( node._id, name ) || bEdited;
        string inheritID = node._inheritID;
        ImGui::TextUnformatted( "Id" );
        if ( EditorWidgets::drawTextField( "##behaviorTree.id", inheritID, EditorWidth::fill() ) ) // 자식 트리가 이 노드를 짚는 열쇠
            bEdited = _model.setNodeInheritID( node._id, inheritID ) || bEdited;

        // 칸은 스키마와 등록에서 온다 — 칸이나 동작을 더해도 이 패널을 고치지 않는다.
        _bGridEdited                      = SW_FALSE;
        const BehaviorActionParams* pTask = node._params.find<BehaviorActionParams>();
        if ( pTask != nullptr )
        {
            ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "Task" ) );
            if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##behaviorTree.task", pTask->_task.empty() ? "(pick a task)" : pTask->_task.c_str() ) )
            {
                _listTaskName.clear();
                ActionRegistry::collectNames( _listTaskName );
                for ( const string& name : _listTaskName )
                {
                    if ( EditorWidgets::drawSelectable( { name.c_str(), name == pTask->_task } ) )
                        bEdited = _model.selectNodeTask( node._id, name ) || bEdited;
                }
            }
        }
        else
        {
            EditorPropertyGridTarget target{};
            target._pInstance = node._params.getInstance();
            target._pType     = node._params.getType();
            target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &BehaviorTreePanel::onGridEdited, this );
            _grid.drawProperties( target, nullptr, {} );
        }
        if ( node._actionParams.isValid() )
        {
            EditorPropertyGridTarget target{};
            target._pInstance = node._actionParams.getInstance();
            target._pType     = node._actionParams.getType();
            target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &BehaviorTreePanel::onGridEdited, this );
            _grid.drawProperties( target, nullptr, {} );
        }
        if ( _bGridEdited != SW_FALSE )
            _model.commitNodeParams( node._id ); // 연속 편집은 상호작용 구간 하나라 한 번의 되돌리기다
        if ( bEdited || _bGridEdited != SW_FALSE )
            _statusText.clear();
    }

    void BehaviorTreePanel::onGridEdited( const PropertyInfo& /*prop*/ )
    {
        _bGridEdited = SW_TRUE;
    }

    void BehaviorTreePanel::drawIssueList()
    {
        if ( _listIssue.empty() )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "No problems" );
            return;
        }
        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "Problems", TextArgumentList().addInteger( "issueCount", static_cast<int64>( _listIssue.size() ) ) ).c_str() );
        for ( const EditorGraphNodeIssue& issue : _listIssue )
        {
            const string where = issue._nodeID != 0 ? _model.makeDisplayName( issue._nodeID ) : string{ "Tree" };
            ImGui::BulletText( "%s: %s", where.c_str(), issue._message.c_str() );
        }
    }
} // namespace sw::editor
