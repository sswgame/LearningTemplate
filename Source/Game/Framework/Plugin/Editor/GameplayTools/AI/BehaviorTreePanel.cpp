/**
 * @file BehaviorTreePanel.cpp
 * @brief 행동 트리 편집 창입니다. 데이터 파일(`*.bt.xml`)을 노드 그래프로 열어 노드 더하기 · 지우기 · 순서 · 부모 바꾸기 · 속성 고치기를 하고 저장합니다.
 * @details 언리얼 Behavior Tree 에디터의 자리입니다. 노드 그래프 캔버스(`EditorNodeGraph`)와 판단(`EditorNodeGraphRules`)은 에디터의 것을 쓰고, 트리의 편집 상태는 화면 없는 모델
 *          (`BehaviorTreeEditModel`)이 가진다. 문서는 `EditorDocumentPanel` 의 Data 종류 가운데 접미 `.bt.xml` 만 받는다(같은 Data 종류의 VFX 미리보기가 `.vfx.xml` 만 받는 것과 같다).
 *          노드 위치는 파일에 없다 - 편집할 때마다 트리 모양대로 자동 배치한다(루트가 왼쪽, 자식이 오른쪽, 형제 순서가 위에서 아래 = 우선순위).
 *          플레이 중에는 선택한 오브젝트의 `AIControllerComponent` 가 쥔 실행기(`BehaviorTreeRunner`)의 활성 노드를 같은 깊이 우선 번호로 맞춰 "running" 으로 표시한다(언리얼 BT 디버거에서 깜빡이는 노드).
 *          이 종류는 경로 규칙(`AssetTypeDesc::PathRule`)을 두지 않아 카탈로그 편집기(표)의 파일 목록에 없다 - 같은 파일을 두 편집기가 쥐지 않게 한다(`BehaviorTreeAsset::kDataType`).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorGraphDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorNodeGraph.h"
#include "Editor/Shell/Widget/EditorNodeGraphID.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"
#include "Editor/Shell/Widget/PropertyGrid/EditorPropertyGrid.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/BehaviorTreeDebugUtil.h"
#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/BehaviorTreeEditModel.h"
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
        /**
         * @class BehaviorTreePanel
         * @brief 행동 트리 데이터 파일 하나를 노드 그래프로 편집하는 창입니다.
         * @details 캔버스는 그래프 문서 기반(`EditorGraphDocumentPanelBase`)이 든다. 트리는 모델이 쥐어 애셋 틀(`EditorGraphDocumentPanel<T>`)은 쓰지 않는다.
         */
        class BehaviorTreePanel final : public EditorGraphDocumentPanelBase
        {
        public:
            /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 열기(`EditorPanelCollectionSubsystem::setPanelOpen<…>`)가 모두 이 상수에서 온다. */
            static constexpr const utf8* kPanelID = "behavior_tree";
            /** @brief 창 제목입니다(ImGui 창 이름 - 자체 테스트가 창을 찾을 때 이 상수를 쓴다). */
            static constexpr const utf8* kPanelTitle = "Behavior Tree";

            BehaviorTreePanel();

            const utf8* getPanelTitle() const override { return kPanelTitle; }

        private:
            /** @brief 자동 배치 결과 노드 하나의 캔버스 좌표입니다. */
            struct Placement
            {
                uint32 _id{ 0 };
                float2 _position{};
            };

        protected:
            bool               canAcceptDocumentPath( string_view assetPath ) const override;
            string             captureDocumentText() const override;
            [[nodiscard]] bool applyDocumentText( string_view text ) override;
            void               drawDocumentContent() override;
            [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

        private:
            // 그리기
            void drawToolbar();
            void drawCanvasArea();
            void drawNode( const BehaviorTreeEditModel::Node& node, bool bActive );
            void drawSidePanel();
            void drawInspector( BehaviorTreeEditModel::Node& node );
            /** @brief 노드 매개변수 구조체 하나를 칸 그리드로 그립니다. 편집은 `onGridEdited` 로 모인다. */
            void drawParamsGrid( InstancedStruct& params );
            void drawIssueList();
            /** @brief 칸 그리드가 값을 고쳤습니다. 인스펙터가 한 번의 편집으로 알립니다. */
            void onGridEdited( const PropertyInfo& prop );
            void handleCanvasInteractions();
            /** @brief 노드 추가 팝업이 열릴 때 묻는 노드 종류 목록입니다. */
            static void collectAddTypes( vector<EditorGraphNodeType>& outListType );
            /**
             * @brief 캔버스 단축키 Ctrl+C · X · V · D 와 노드 오른쪽 클릭 메뉴(복제 · 지우기)를 받습니다. 단위는 하위 트리다(언리얼 BT 와 같다).
             * @details 복사 버퍼는 고른 첫 노드를 루트로 한 트리 글이고(`BehaviorTreeEditModel::writeSubtree`), 붙여 넣기는 고른 노드의 맨 뒤 자식(빈 트리면 루트)이다.
             */
            void handleEditCommands();
            /** @brief 붙이거나 복제한 하위 트리 @p newID 를 고르고 구조 편집으로 남깁니다. 실패면 이유를 상태 줄에 둡니다. */
            void               attachPastedSubtree( const expected<uint32>& newID );
            [[nodiscard]] bool tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const;

            // 편집
            void    addNodeFromSelection( BehaviorNodeType type );
            void    markStructureChanged();
            void    layoutTree();
            float32 layoutNode( uint32 id, uint32 depth, float32& inoutNextRow );

        private:
            ReadResult loadDocument( string_view path ) override;

        private:
            BehaviorTreeEditModel        _model;
            vector<EditorGraphNodeIssue> _listIssue;
            vector<Placement>            _listPlacement;
            vector<uint32>               _listPreorder;
            vector<string>               _listTaskName;
            EditorPropertyGrid           _grid;
            string                       _statusText;
            uint64                       _listGeneration; ///< `_listIssue` · `_listPreorder` 와 캔버스의 문제 노드를 모은 모델 세대(`BehaviorTreeEditModel::getGeneration`)
            uint32                       _selectedID;
            uint8                        _bLayoutPending : 1;
            uint8                        _bSelectPending : 1;
            uint8                        _bGridEdited    : 1;
        };

        struct BehaviorTreePanelInternal
        {
            static constexpr int32            kMoveUp             = -1;                                        ///< 자식 목록에서 한 칸 위로
            static constexpr EditorTextExtent kInitialSize        = EditorTextExtent::ofText( 147.0f, 37.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr const utf8*      kCanvasID           = "BehaviorTreeCanvas";
            static constexpr string_view      kClipboardType      = "BehaviorTree"; ///< 그래프 복사 버퍼의 종류 열쇠 — 다른 그래프에는 붙지 않는다
            static constexpr const utf8*      kCanvasSettingsFile = "BehaviorTreeCanvas.json";
            static constexpr float32          kSidePanelColumns   = 49.0f;  ///< 글자 칸 수
            static constexpr float32          kColumnSpacing      = 260.0f; ///< 깊이마다 오른쪽으로 벌리는 간격(캔버스 좌표)
            static constexpr float32          kRowSpacing         = 110.0f; ///< 잎 하나마다 아래로 벌리는 간격(캔버스 좌표)

            // 핀 번호 = 노드 번호 × 2 + (나가는 핀이면 1). 노드 하나에 들어오는 핀(부모 쪽)과 나가는 핀(자식 쪽)이 하나씩이다.
            static uint32 makeInputPin( uint32 nodeID ) { return nodeID * 2; }
            static uint32 makeOutputPin( uint32 nodeID ) { return nodeID * 2 + 1; }
            static uint32 decodeNode( uint32 pinID ) { return pinID / 2; }
            static bool   isOutputPin( uint32 pinID ) { return pinID % 2 == 1; }

            static ImVec4 getTypeColor( BehaviorNodeType type )
            {
                switch ( BehaviorTree::getCategory( type ) )
                {
                    case BehaviorNodeCategory::Leaf:
                        return EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) );
                    case BehaviorNodeCategory::Decorator:
                        return EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "Accent" ) );
                    case BehaviorNodeCategory::Composite:
                        break;
                }
                return EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Info" ) );
            }

            /** @brief 캔버스 노드의 한 줄 요약을 그립니다. 칸은 종류의 스키마 값에 있고, 요약할 칸이 없는 종류는 그리지 않는다. */
            static void drawSummary( const BehaviorTreeEditModel::Node& node )
            {
                if ( const BehaviorConditionDecoratorParams* pDecorator = node._params.find<BehaviorConditionDecoratorParams>() )
                    ImGui::TextDisabled( "%s", pDecorator->_test.c_str() );
                else if ( const BehaviorConditionParams* pCondition = node._params.find<BehaviorConditionParams>() )
                    ImGui::TextDisabled( "%s", pCondition->_test.c_str() );
                else if ( const BehaviorTimedParams* pTimed = node._params.find<BehaviorTimedParams>() )
                    ImGui::TextDisabled( "%.2f s", pTimed->_duration.toSeconds() );
                else if ( const BehaviorRepeatParams* pRepeat = node._params.find<BehaviorRepeatParams>() )
                    ImGui::TextDisabled( "x%d", pRepeat->_count );
                else if ( const BehaviorMoveToParams* pMove = node._params.find<BehaviorMoveToParams>() )
                    ImGui::TextDisabled( "-> %s", pMove->_key.c_str() );
                else if ( const BehaviorSubTreeParams* pSubTree = node._params.find<BehaviorSubTreeParams>() )
                    ImGui::TextDisabled( "%s", pSubTree->_tree.empty() ? pSubTree->_slot.c_str() : pSubTree->_tree.c_str() );
            }

            /** @brief 노드 종류의 열거자 목록입니다(선언 순서, 리플렉션 `ENUM()`). 열거형이 등록되지 않았으면 비어 있다. */
            static const vector<EnumInfo::EnumeratorInfo>& getNodeTypes()
            {
                static const vector<EnumInfo::EnumeratorInfo> s_listEmpty;
                const EnumInfo* const                         pInfo = EnumNameCache::findEnumInfo<BehaviorNodeType>();
                return pInfo != nullptr ? pInfo->_listEnumerator : s_listEmpty;
            }
        };
    } // namespace

    SW_EDITOR_PANEL( BehaviorTreePanel, BehaviorTreePanel::kPanelID, EditorPanelCategory::Custom, Extension );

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
        , _listGeneration{ 0 } // 모델의 세대는 1 부터라 첫 그리기에 모은다
        , _selectedID{ BehaviorTreeEditModel::kNoNode }
        , _bLayoutPending{ SW_TRUE }
        , _bSelectPending{ SW_FALSE }
        , _bGridEdited{ SW_FALSE }
    {
        _model.setDocumentEditRecorder( getDocumentEditRecorder() );         // 문서 편집 알림은 모델이 낸다(감사 E-16)
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Base", "Text" ) } ); // 부모 → 자식 흐름 핀 하나
        _nodeGraph.setAutoLayout( true );                                    // 노드 자리는 트리 배치(layoutTree)가 정한다 — 정렬 메뉴를 감춘다(언리얼 BT 에디터도 자동 배치)
    }

    bool BehaviorTreePanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, BehaviorTreeAsset::kAssetType );
    }

    ReadResult BehaviorTreePanel::loadDocument( string_view path )
    {
        // 읽지 못하면 열린 트리 · 고름이 그대로다(모델이 새 값에 읽고 다 읽었을 때만 넘겨받는다).
        const ReadResult result = _model.loadDocument( path );
        _statusText             = _model.getStatus();
        if ( result == ReadResult::Invalid )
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
        const optional<DiskPath> diskPath = getDocumentDiskPath(); // 읽은 그 자리
        if ( diskPath.has_value() == false )
            return false; // 이유는 toDiskPath 가 남겼다
        _model.collectNodeIssues( _listIssue );
        if ( _listIssue.empty() == false )
            SW_LOG_WARNING_ID( "BehaviorTreePanel.SavingBehaviorTreeProblems", "Saving behavior tree '%#' with %# problems - the game will not load it until they are fixed", path.c_str(), _listIssue.size() );
        const expected<string> saveText = _model.makeSaveText(); // 변형(`_base`)은 부모와의 차이로 쓴다
        if ( saveText.has_value() == false )
        {
            _statusText = StringUtil::toString( saveText.error() );
            SW_LOG_ERROR_ID( "BehaviorTreePanel.BehaviorTreeVariantNotSaved", "Behavior tree '%#' was not saved: %#", path.c_str(), saveText.error() );
            return false;
        }
        const string           completeText = _model.write(); // 차이(`_base`)면 부모와 같은 칸을 뺐다 — 펼친 글이 짝이다
        const AssetWriteResult saved        = writer.save( *diskPath, [&saveText, &completeText]( const AbsolutePath& writable )
        { return AssetComposer::saveText( writable, AssetComposer::SaveText::makeWithComplete( *saveText, completeText ) ); } );
        if ( saved == AssetWriteResult::Refused )
        {
            _statusText = SW_LOCKEY( "EdPlugin", "BTreeNotSavedRefused" );
            return false; // 문이 이미 알렸다
        }
        if ( saved == AssetWriteResult::Failed )
        {
            _statusText = SW_LOCKEY( "EdPlugin", "BTreeWriteFailed" );
            SW_LOG_ERROR_ID( "BehaviorTreePanel.BehaviorTreeFileCould3", "Behavior tree file '%#' could not be written", diskPath->c_str() );
            return false;
        }
        _statusText = _listIssue.empty() ? SW_LOCKEY( "EdPlugin", "BTreeSaved" ) : SW_LOCKEY( "EdPlugin", "BTreeSavedWithProblems" );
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
            SW_LOG_WARNING_ID( "BehaviorTreePanel.BehaviorTreeUndoSnapshot", "Behavior tree undo snapshot could not be read: %#", parsed.error() );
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

        // 모델 세대가 같으면 세 목록이 그대로다 — 깊이 우선 번호는 노드마다 선형 탐색을 하고 문제 목록은 글을 복사하므로 프레임마다 모으지 않는다.
        if ( _model.getGeneration() != _listGeneration )
        {
            _model.collectNodeIssues( _listIssue );
            _model.collectPreorder( _listPreorder );
            vector<EditorGraphNodeIssue> listNodeIssue;
            for ( const EditorGraphNodeIssue& issue : _listIssue )
            {
                if ( issue._nodeID != 0 ) // 0 은 트리 전체의 문제라 노드 위에 그리지 않는다
                    listNodeIssue.push_back( issue );
            }
            _nodeGraph.setNodeIssues( std::move( listNodeIssue ) );
            _listGeneration = _model.getGeneration();
        }
        drawCanvasArea();
        ImGui::SameLine();
        drawSidePanel();
    }

    void BehaviorTreePanel::drawToolbar()
    {
        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            drawDocumentOpenBar( "behaviorTree" );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "behaviorTree", nullptr );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "behaviorTree", nullptr );
            ImGui::SameLine();
            const bool bEditable = getLoadedAssetPath().empty() == false && isDocumentLoadFailed() == false;
            if ( bEditable )
            {
                if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##behaviorTree.add", "Add node..." ) )
                {
                    for ( const EnumInfo::EnumeratorInfo& enumerator : BehaviorTreePanelInternal::getNodeTypes() )
                    {
                        const BehaviorNodeType type = static_cast<BehaviorNodeType>( enumerator._value );
                        if ( EditorWidgets::drawSelectable( { EnumNameCache::getEnumName( type ) } ) )
                            addNodeFromSelection( type ); // 거절하면 상태 줄이 이유를 알린다
                    }
                }
                EditorAutomationTags::record( "behaviorTree.add" );
                ImGui::SameLine();
                const bool bHasSelection = _model.find( _selectedID ) != nullptr;
                const bool bMoveUp       = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Up" ) } );
                const bool bMoveDown     = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Down" ) } );
                const bool bDelete       = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Delete" ) } );
                if ( bHasSelection )
                {
                    if ( bMoveUp && _model.moveChild( _selectedID, BehaviorTreePanelInternal::kMoveUp ) )
                        markStructureChanged();
                    if ( bMoveDown && _model.moveChild( _selectedID, 1 ) )
                        markStructureChanged();
                    if ( bDelete && _model.removeNodes( { _selectedID } ) )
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
        const float32             sideWidth = EditorChrome::measureColumns( BehaviorTreePanelInternal::kSidePanelColumns );
        EditorChrome::SectionDesc canvasDesc{};
        canvasDesc._pID                = "BehaviorTreeCanvasRegion";
        canvasDesc._childSize          = EditorSize{ EditorWidth::measured( ImGui::GetContentRegionAvail().x - sideWidth - ImGui::GetStyle().ItemSpacing.x ), EditorHeight::inherit() };
        canvasDesc._flags              = EditorSectionFlags::NoScrollbar | EditorSectionFlags::NoScrollWithMouse;
        const ScopedEditorChild canvas = EditorChrome::beginSection( canvasDesc );

        string                    liveRunnerName;
        const BehaviorTreeRunner* pRunner = BehaviorTreeDebugUtil::findForFocusedSelection( getLoadedAssetPath(), liveRunnerName );
        if ( liveRunnerName.empty() == false )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "Live", TextArgumentList().addText( "liveRunnerName", liveRunnerName.c_str() ) ).c_str() );

        if ( _nodeGraph.beginCanvas( BehaviorTreePanelInternal::kCanvasID, BehaviorTreePanelInternal::kCanvasSettingsFile, "behaviorTree" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "TheNodeEditorCouldNotBeCreated" ) );
            return;
        }

        for ( size_t index = 0; index < _listPreorder.size(); ++index )
        {
            const BehaviorTreeEditModel::Node* pNode = _model.find( _listPreorder[index] );
            if ( pNode == nullptr )
                continue;
            const bool bActive = pRunner != nullptr && pRunner->isNodeActive( static_cast<int32>( index ) );
            drawNode( *pNode, bActive );
        }
        for ( const uint32 id : _listPreorder )
        {
            const BehaviorTreeEditModel::Node* pNode = _model.find( id );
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

        _nodeGraph.drawNodeIssues();

        handleCanvasInteractions();

        if ( _nodeGraph.tryGetSelectedNode( _selectedID ) == false )
            _selectedID = BehaviorTreeEditModel::kNoNode;

        _nodeGraph.finishCanvas( _model.getNodeCount() );
    }

    void BehaviorTreePanel::drawNode( const BehaviorTreeEditModel::Node& node, bool bActive )
    {
        using Internal = BehaviorTreePanelInternal;
        _nodeGraph.beginNode( node._id );
        if ( node._parent != BehaviorTreeEditModel::kNoNode )
        {
            _nodeGraph.beginPin( Internal::makeInputPin( node._id ), EditorPinType::Input );
            _nodeGraph.drawPinIcon( 0, true );
            _nodeGraph.endPin();
            ImGui::SameLine();
        }
        ImGui::TextColored( Internal::getTypeColor( node._type ), "%s", EnumNameCache::getEnumName( node._type ) );
        const string_view display = BehaviorTreeEditModel::getDisplayName( node );
        if ( display != EnumNameCache::getEnumName( node._type ) )
            ImGui::TextUnformatted( display.data(), display.data() + display.size() );
        Internal::drawSummary( node );
        if ( bActive )
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "running" );
        if ( BehaviorTree::getCategory( node._type ) != BehaviorNodeCategory::Leaf )
        {
            _nodeGraph.beginPin( Internal::makeOutputPin( node._id ), EditorPinType::Output );
            ImGui::TextUnformatted( "children" );
            ImGui::SameLine();
            _nodeGraph.drawPinIcon( 0, node._listChild.empty() == false );
            _nodeGraph.endPin();
        }
        _nodeGraph.endNode();
    }

    bool BehaviorTreePanel::tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        const BehaviorTreeEditModel::Node* pNode = _model.find( BehaviorTreePanelInternal::decodeNode( pinID ) );
        if ( pNode == nullptr )
            return false;
        const bool bOutput = BehaviorTreePanelInternal::isOutputPin( pinID );
        if ( bOutput && BehaviorTree::getCategory( pNode->_type ) == BehaviorNodeCategory::Leaf )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = bOutput == false;
        return true;
    }

    void BehaviorTreePanel::collectAddTypes( vector<EditorGraphNodeType>& outListType )
    {
        outListType.clear();
        for ( const EnumInfo::EnumeratorInfo& enumerator : BehaviorTreePanelInternal::getNodeTypes() )
        {
            const BehaviorNodeType type = static_cast<BehaviorNodeType>( enumerator._value );
            outListType.push_back( EditorGraphNodeType{ EnumNameCache::getEnumName( type ), EnumNameCache::getEnumName( BehaviorTree::getCategory( type ) ), static_cast<uint32>( enumerator._value ) } );
        }
    }

    void BehaviorTreePanel::handleCanvasInteractions()
    {
        // 새 링크 = 부모 바꾸기. 방향(나가는 핀에서 들어오는 핀)과 타입 판정, 거절 표시는 프레임워크(`EditorNodeGraph::queryNewLink`)가 한다.
        uint32 fromPin{ 0 };
        uint32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &BehaviorTreePanel::tryGetGraphPin, this ), fromPin, toPin ) )
        {
            const uint32 parentID = BehaviorTreePanelInternal::decodeNode( fromPin );
            const uint32 childID  = BehaviorTreePanelInternal::decodeNode( toPin );
            if ( _model.reparent( childID, parentID ) )
                markStructureChanged();
            else
                _statusText = SW_LOCKEY( "EdPlugin", "BTreeLinkNotAllowed" );
        }

        // 빈 곳을 오른쪽 클릭하면 노드 검색 팝업이 열린다. 고른 노드는 선택한 노드의 맨 뒤 자식(트리가 비었으면 루트)이다.
        // 종류 목록은 팝업이 열린 프레임에만 모은다(닫힌 프레임마다 짓지 않는다).
        uint32 typeID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( SW_DELEGATE_FUNCTION( EditorNodeGraph::CollectNodeTypesDelegate, &BehaviorTreePanel::collectAddTypes ), typeID, canvasPosition ) )
            addNodeFromSelection( static_cast<BehaviorNodeType>( typeID ) ); // 거절하면 상태 줄이 이유를 알린다

        handleEditCommands(); // 잘라내기가 지우므로 아래 지우기 처리보다 먼저

        // 삭제: 노드는 그 아래까지 지우고, 링크만 지우는 것은 거절한다(링크를 끊으면 루트가 둘이 된다 - 노드를 지우거나 다른 부모로 이어 옮긴다).
        EditorGraphRemoval removal;
        _nodeGraph.collectRemovals( removal, EditorGraphLinkRemoval::Reject );
        if ( removal._rejectedLinkCount > 0 )
            _statusText = SW_LOCKEY( "EdPlugin", "BTreeLinkNotDeletable" );
        if ( _model.removeNodes( removal._listNodeID ) )
        {
            _selectedID = BehaviorTreeEditModel::kNoNode;
            markStructureChanged();
        }
    }

    void BehaviorTreePanel::attachPastedSubtree( const expected<uint32>& newID )
    {
        if ( newID.has_value() == false )
        {
            _statusText = StringUtil::toString( newID.error() );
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
            void insertFragment( const Fragment& fragment, EditorGraphEditCommand command, const float2& /*offset*/ )
            {
                if ( command == EditorGraphEditCommand::Duplicate )
                {
                    _panel.attachPastedSubtree( _panel._model.duplicateSubtree( fragment._sourceID ) );
                    return;
                }
                const uint32 parentID = _panel._model.getRootID() == BehaviorTreeEditModel::kNoNode ? BehaviorTreeEditModel::kNoNode : _panel._selectedID;
                if ( parentID == BehaviorTreeEditModel::kNoNode && _panel._model.getRootID() != BehaviorTreeEditModel::kNoNode )
                {
                    _panel._statusText = SW_LOCKEY( "EdPlugin", "BTreeSelectParentFirst" );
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
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "BehaviorNodeContext" ) )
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
        _nodeGraph.processEditCommands( BehaviorTreePanelInternal::kClipboardType, policy );
    }

    void BehaviorTreePanel::addNodeFromSelection( BehaviorNodeType type )
    {
        uint32 parentID = _selectedID;
        if ( _model.getRootID() == BehaviorTreeEditModel::kNoNode )
        {
            parentID = BehaviorTreeEditModel::kNoNode;
        }
        else if ( _model.find( parentID ) == nullptr )
        {
            _statusText = SW_LOCKEY( "EdPlugin", "BTreeSelectParentFirst" );
            return;
        }
        const expected<uint32> id = _model.addNode( parentID, type );
        if ( id.has_value() == false )
        {
            _statusText = SW_LOCKEY( "EdPlugin", "BTreeNodeCannotTakeChild" );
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
        const BehaviorTreeEditModel::Node* pNode = _model.find( id );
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
        EditorChrome::SectionDesc sideDesc{};
        sideDesc._pID                      = "BehaviorTreeSide";
        sideDesc._flags                    = EditorSectionFlags::Border;
        const ScopedEditorChild      side  = EditorChrome::beginSection( sideDesc );
        BehaviorTreeEditModel::Node* pNode = _model.findForEdit( _selectedID ); // 그리드가 칸을 고치면 drawInspector 가 commitNodeParams 로 알린다
        if ( pNode != nullptr )
            drawInspector( *pNode );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "SelectANodeToEditItRightClick" ) );
        ImGui::Separator();
        drawIssueList();
    }

    void BehaviorTreePanel::drawInspector( BehaviorTreeEditModel::Node& node )
    {
        using Internal = BehaviorTreePanelInternal;
        ImGui::TextColored( Internal::getTypeColor( node._type ), "%s", EnumNameCache::getEnumName( node._type ) );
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
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##behaviorTree.task", pTask->_task.empty() ? "(pick a task)" : pTask->_task.c_str() ) )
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
            drawParamsGrid( node._params );
        }
        if ( node._actionParams.isValid() )
            drawParamsGrid( node._actionParams );
        if ( _bGridEdited != SW_FALSE )
            _model.commitNodeParams( node._id ); // 연속 편집은 상호작용 구간 하나라 한 번의 되돌리기다
        if ( bEdited || _bGridEdited != SW_FALSE )
            _statusText.clear();
    }

    void BehaviorTreePanel::drawParamsGrid( InstancedStruct& params )
    {
        EditorPropertyGridTarget target{};
        target._pInstance = params.getInstance();
        target._pType     = params.getType();
        target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &BehaviorTreePanel::onGridEdited, this );
        _grid.drawProperties( target, nullptr, {} );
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
            const BehaviorTreeEditModel::Node* pNode = _model.find( issue._nodeID ); // 0 은 트리 전체의 문제라 찾지 못한다
            const string_view                  where = pNode != nullptr ? BehaviorTreeEditModel::getDisplayName( *pNode ) : string_view{ "Tree" };
            ImGui::BulletText( "%.*s: %s", static_cast<int>( where.size() ), where.data(), issue._message.c_str() );
        }
    }
} // namespace sw::editor
