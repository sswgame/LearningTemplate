#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/BehaviorTreeEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Reflection/InstancedStruct.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct BehaviorTreeEditModelInternal
        {
            static constexpr float32 kColumnSpacing = 260.0f; ///< 깊이마다 오른쪽으로 벌리는 간격(캔버스 좌표)
            static constexpr float32 kRowSpacing    = 110.0f; ///< 잎 하나마다 아래로 벌리는 간격(캔버스 좌표)

            /** @brief 노드 @p nodeID(0 은 트리 전체)의 문제 하나를 적습니다. */
            static void addIssue( ValidationContext& context, const uint32 nodeID, const string_view message )
            {
                context.setSource( static_cast<uint64>( nodeID ), context.getSourceLabel() );
                context.addError( "BehaviorTreeEdit.Issue", "%#", message );
            }

            /** @brief 노드 하나를 읽지 못한 이유입니다. 대상은 노드의 요소 이름입니다. */
            static Error makeNodeError( const XMLNode& node, const utf8* pReason )
            {
                return Error{ Error::Type::InvalidArgument, pReason, node.getName() };
            }

            /** @brief 작업 노드의 동작을 @p task 로 바꿉니다. 칸은 그 동작의 기본값이 됩니다. 등록되지 않은 이름이면 칸이 비어 있습니다. */
            static void selectTask( BehaviorTreeNodeData& inoutData, string_view task )
            {
                BehaviorActionParams* const pParams = inoutData._params.find<BehaviorActionParams>();
                if ( pParams == nullptr )
                    return;
                pParams->_task = string( task );
                inoutData._listRawParam.clear();
                const ActionEntry* const pEntry = ActionRegistry::find( task );
                inoutData._actionParams         = pEntry != nullptr ? InstancedStruct( *pEntry->_pParamsOps ) : InstancedStruct{};
            }
        };
    } // namespace

    const BehaviorTreeEditModel::Node* BehaviorTreeEditModel::find( uint32 id ) const
    {
        // 캔버스가 프레임마다 노드 수만큼 부르므로 이분 탐색이다(번호 순서는 `_listNode` 의 불변식)
        return VectorUtil::findSortedBy<&Node::_id>( _listNode, id );
    }

    BehaviorTreeEditModel::Node* BehaviorTreeEditModel::findForEdit( uint32 id )
    {
        return const_cast<Node*>( std::as_const( *this ).find( id ) );
    }

    BehaviorTreeEditModel::Node* BehaviorTreeEditModel::findMutable( uint32 id )
    {
        ++_generation;
        return findForEdit( id );
    }

    bool BehaviorTreeEditModel::canHoldChild( const Node& parent ) const
    {
        return BehaviorTree::isChildCountValid( parent._type, parent._listChild.size() + 1 );
    }

    uint32 BehaviorTreeEditModel::getDepth( uint32 id ) const
    {
        uint32      depth = 0;
        const Node* pNode = find( id );
        while ( pNode != nullptr && pNode->_parent != kNoNode )
        {
            ++depth;
            pNode = find( pNode->_parent );
        }
        return depth;
    }

    uint32 BehaviorTreeEditModel::getSubtreeHeight( uint32 id ) const
    {
        const Node* pNode = find( id );
        if ( pNode == nullptr )
            return 0;
        uint32 height = 0;
        for ( const uint32 childID : pNode->_listChild )
        {
            height = MathUtil::max( height, getSubtreeHeight( childID ) + 1 );
        }
        return height;
    }

    expected<uint32> BehaviorTreeEditModel::addNodeWithoutNotify( uint32 parentID, BehaviorNodeType type )
    {
        if ( parentID == kNoNode )
        {
            if ( _rootID != kNoNode )
                return unexpected( Error{ Error::Type::AlreadyExists, "the tree already has a root" } );
        }
        else
        {
            const Node* pParent = find( parentID );
            if ( pParent == nullptr || canHoldChild( *pParent ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "the parent does not exist or cannot take a child" } );
            if ( BehaviorTreeNames::kDepthLimits.allowsDepth( getDepth( parentID ) + 1 ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "the node would be nested too deep" } );
        }

        Node node{};
        node._id     = _nextID++;
        node._parent = parentID;
        BehaviorTreeXML::resetNodeProperties( type, node );
        _listNode.push_back( std::move( node ) );
        markStructureChanged();

        const uint32 newID = _listNode.back()._id;
        if ( parentID == kNoNode )
            _rootID = newID;
        else
            findMutable( parentID )->_listChild.push_back( newID ); // 부모는 위에서 찾았다 - 다시 찾는 까닭은 push_back 이 포인터를 무효로 하기 때문이다
        return newID;
    }

    void BehaviorTreeEditModel::collectSubtree( uint32 id, vector<uint32>& outListID ) const
    {
        outListID.push_back( id );
        const Node* pNode = find( id );
        if ( pNode == nullptr )
            return;
        for ( const uint32 childID : pNode->_listChild )
        {
            collectSubtree( childID, outListID );
        }
    }

    void BehaviorTreeEditModel::detachFromParent( Node& node )
    {
        Node* pParent = findMutable( node._parent );
        if ( pParent != nullptr )
            VectorUtil::removeValue( pParent->_listChild, node._id );
        node._parent = kNoNode;
    }

    bool BehaviorTreeEditModel::removeNodeWithoutNotify( uint32 id )
    {
        Node* pNode = findMutable( id );
        if ( pNode == nullptr )
            return false;
        vector<uint32> listRemoved;
        collectSubtree( id, listRemoved );
        detachFromParent( *pNode );
        if ( id == _rootID )
            _rootID = kNoNode;
        VectorUtil::removeIf( _listNode, [&listRemoved]( const Node& node )
        { return VectorUtil::contains( listRemoved, node._id ); } );
        markStructureChanged();
        return true;
    }

    bool BehaviorTreeEditModel::shiftChild( uint32 id, int32 delta )
    {
        const Node* pNode   = find( id );
        Node*       pParent = pNode != nullptr ? findMutable( pNode->_parent ) : nullptr;
        if ( pParent == nullptr )
            return false;
        vector<uint32>&       listChild = pParent->_listChild;
        const optional<int32> found     = VectorUtil::findIndex<int32>( listChild, id );
        if ( found.has_value() == false )
            return false; // 부모의 자식 목록에 없다 — 지울 자리가 없다(end() 를 지우지 않는다)
        const int32 index     = *found;
        const int32 lastIndex = static_cast<int32>( listChild.size() ) - 1;
        const int32 target    = MathUtil::clamp( index + delta, 0, lastIndex );
        if ( target == index )
            return false;
        VectorUtil::removeAt( listChild, index );
        listChild.insert( listChild.begin() + target, id );
        markStructureChanged();
        return true;
    }

    bool BehaviorTreeEditModel::moveUnderParent( uint32 id, uint32 newParentID )
    {
        Node*       pNode      = findMutable( id );
        const Node* pNewParent = find( newParentID );
        if ( pNode == nullptr || pNewParent == nullptr )
            return false;
        const bool bIsRoot     = pNode->_parent == kNoNode;
        const bool bSameParent = pNode->_parent == newParentID;
        if ( bIsRoot || bSameParent )
            return false;
        vector<uint32> listSubtree;
        collectSubtree( id, listSubtree );
        if ( VectorUtil::contains( listSubtree, newParentID ) )
            return false; // 제 자손 아래로는 못 간다
        if ( canHoldChild( *pNewParent ) == false )
            return false;
        if ( BehaviorTreeNames::kDepthLimits.allowsDepth( getDepth( newParentID ) + 1 + getSubtreeHeight( id ) ) == false )
            return false;
        detachFromParent( *pNode );
        pNode->_parent = newParentID;
        findMutable( newParentID )->_listChild.push_back( id );
        markStructureChanged();
        return true;
    }

    void BehaviorTreeEditModel::collectPreorder( vector<uint32>& outListID ) const
    {
        outListID.clear();
        if ( _rootID != kNoNode )
            collectSubtree( _rootID, outListID );
    }

    string_view BehaviorTreeEditModel::getDisplayName( const Node& node )
    {
        if ( node._name.empty() == false )
            return node._name;
        const BehaviorActionParams* pAction = node._params.find<BehaviorActionParams>();
        if ( pAction != nullptr && pAction->_task.empty() == false )
            return pAction->_task;
        return EnumNameCache::getEnumName( node._type );
    }

    void BehaviorTreeEditModel::validate( ValidationContext& context ) const
    {
        using Internal = BehaviorTreeEditModelInternal;
        if ( _rootID == kNoNode )
        {
            BehaviorTreeEditModelInternal::addIssue( context, 0, "The tree has no root node - right-click the canvas to add one" );
            return;
        }
        for ( const Node& node : _listNode )
        {
            if ( BehaviorTree::isChildCountValid( node._type, node._listChild.size() ) == false )
                Internal::addIssue( context, node._id, EnumNameCache::getEnumText( BehaviorTree::getCategory( node._type ) ) );
            const auto addConditionIssue = [&]( const string& text )
            {
                ConditionExpr expr;
                if ( text.empty() )
                {
                    BehaviorTreeEditModelInternal::addIssue( context, node._id, "Write a condition" );
                }
                else
                {
                    const expected<void> compiled = ConditionExpr::tryCompile( text, expr, GameFlags::makeNameResolver() ); // 런타임 읽기(`BehaviorTreeAsset`)와 같은 표
                    if ( compiled.has_value() == false )
                        BehaviorTreeEditModelInternal::addIssue( context, node._id, string( compiled.error().detail().data(), compiled.error().detail().size() ) );
                }
            };
            const BehaviorActionParams* pAction = node._params.find<BehaviorActionParams>();
            if ( pAction != nullptr )
            {
                if ( pAction->_task.empty() )
                {
                    BehaviorTreeEditModelInternal::addIssue( context, node._id, "Pick a task" );
                }
                else if ( ActionRegistry::find( pAction->_task ) == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> message;
                    message.appendFormat( "No action named '%#' is registered - the game would not load this tree", pAction->_task );
                    BehaviorTreeEditModelInternal::addIssue( context, node._id, message.toString() );
                }
            }
            const BehaviorConditionParams* pCondition = node._params.find<BehaviorConditionParams>();
            if ( pCondition != nullptr )
                addConditionIssue( pCondition->_test );
            const BehaviorConditionDecoratorParams* pDecorator = node._params.find<BehaviorConditionDecoratorParams>();
            if ( pDecorator != nullptr )
                addConditionIssue( pDecorator->_test );
            const BehaviorMoveToParams* pMove = node._params.find<BehaviorMoveToParams>();
            if ( pMove != nullptr )
            {
                if ( pMove->_key.empty() )
                    BehaviorTreeEditModelInternal::addIssue( context, node._id, "Set a blackboard key" );
                if ( pMove->_repathDistance < 0.0f )
                    BehaviorTreeEditModelInternal::addIssue( context, node._id, "The repath distance must not be negative" );
            }
            const BehaviorTimedParams* pTimed = node._params.find<BehaviorTimedParams>();
            if ( pTimed != nullptr && pTimed->_duration < Duration::zero() )
                BehaviorTreeEditModelInternal::addIssue( context, node._id, "Seconds must not be negative" );
            const BehaviorRepeatParams* pRepeat = node._params.find<BehaviorRepeatParams>();
            if ( pRepeat != nullptr && pRepeat->_count < 0 )
                BehaviorTreeEditModelInternal::addIssue( context, node._id, "The repeat count must not be negative" );
            const BehaviorSubTreeParams* pSubTree = node._params.find<BehaviorSubTreeParams>();
            if ( pSubTree != nullptr && pSubTree->_tree.empty() == pSubTree->_slot.empty() )
                BehaviorTreeEditModelInternal::addIssue( context, node._id, "A SubTree needs exactly one of tree / slot" );
        }
    }

    void BehaviorTreeEditModel::collectNodeIssues( vector<EditorGraphNodeIssue>& outListIssue ) const
    {
        if ( _issueGeneration != _generation )
        {
            ValidationContext context;
            validate( context );
            _listIssueCache.clear();
            for ( const ValidationIssue& issue : context.getIssues() )
            {
                EditorGraphNodeIssue nodeIssue;
                nodeIssue._nodeID  = static_cast<uint32>( issue._sourceID );
                nodeIssue._message = issue._message;
                _listIssueCache.push_back( std::move( nodeIssue ) );
            }
            _issueGeneration = _generation;
        }
        outListIssue = _listIssueCache;
    }

    expected<uint32> BehaviorTreeEditModel::loadNode( const XMLNode& node, uint32 parentID, uint32 depth, bool bOwnText )
    {
        using Internal = BehaviorTreeEditModelInternal;
        BehaviorNodeType type{};
        if ( BehaviorTreeNames::parse( node.getName(), type ) == false )
        {
            Error error = Internal::makeNodeError( node, "Not a behavior tree node" );
            error.appendDetail( " (known: " ).appendDetail( BehaviorTreeNames::joinNodeTypeNames() ).appendDetail( ")" );
            return unexpected( error );
        }
        if ( BehaviorTreeNames::kDepthLimits.allowsDepth( depth ) == false )
            return unexpected( Internal::makeNodeError( node, "The node is nested too deep" ) );
        if ( BehaviorTree::canHaveChild( type ) == false && node.findChild().isValid() )
            return unexpected( Internal::makeNodeError( node, EnumNameCache::getEnumText( BehaviorTree::getCategory( type ) ) ) );

        Node              value{};
        ValidationContext context( "BehaviorTreeEditModel" );
        const bool        bRead = BehaviorTreeXML::readNodeProperties( node, type, context, value );
        // 방금 고른 동작의 빈 키처럼 편집 중인 칸은 오류여도 값이 들어 있다. 문제는 `validate` 가 노드에 보인다.
        if ( bOwnText == false )
        {
            (void)context.report();
            if ( bRead == false )
                return unexpected( Internal::makeNodeError( node, "The node has a missing, unknown or invalid attribute - see the log" ) );
        }

        const expected<uint32> added = addNodeWithoutNotify( parentID, type ); // 읽기는 편집이 아니다 — 알리지 않는다
        if ( added.has_value() == false )
            return unexpected( Internal::makeNodeError( node, "The node cannot be placed here (a leaf or a decorator that already has a child is its parent)" ) );
        const uint32 id = *added;
        {
            // 읽은 값을 새 노드에 옮긴다. 번호와 부모, 자식 목록은 addNode 가 정한 대로 둔다.
            Node* pNew    = findMutable( id );
            value._id     = pNew->_id;
            value._parent = pNew->_parent;
            *pNew         = std::move( value );
        }
        for ( const XMLNode child : node.children() )
        {
            const expected<uint32> loaded = loadNode( child, id, depth + 1, bOwnText );
            if ( loaded.has_value() == false )
                return loaded;
        }
        return id;
    }

    expected<void> BehaviorTreeEditModel::parse( string_view xmlText )
    {
        return parseTree( xmlText, false );
    }

    expected<void> BehaviorTreeEditModel::parseTree( string_view xmlText, bool bOwnText )
    {
        // `_base` 를 펼쳐 연다. 부모 id 는 들고 있다가 저장이 부모와의 차이로 쓴다(`makeSaveText`).
        XMLDocument document;
        if ( DataDocumentUtil::parseComposed( document, xmlText, "BehaviorTreeEditModel", AssetComposer::forSchema( &DataInheritanceSchema::makeBehaviorTree ) ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "The XML could not be read", document.getLastError() } );
        const XMLNode root = document.getRoot( BehaviorTreeAsset::kXMLRootName );
        if ( root.isValid() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "The file has no <BehaviorTree> root element" } );
        vector<const utf8*> listUnknown;
        if ( root.collectUnknownAttributes( {}, listUnknown ) > 0 )
            return unexpected( Error{ Error::Type::InvalidArgument, "<BehaviorTree> has an unknown attribute", listUnknown[0] } );

        BehaviorTreeEditModel next;
        const XMLNode         first = root.findChild();
        if ( first.isValid() )
        {
            if ( first.findNextSibling().isValid() )
                return unexpected( Error{ Error::Type::InvalidArgument, "The tree has more than one root node - wrap them in a <Selector> or <Sequence>" } );
            const expected<uint32> loaded = next.loadNode( first, kNoNode, 0, bOwnText );
            if ( loaded.has_value() == false )
                return unexpected( loaded.error() );
        }
        next._baseID = DataInheritance::findBasePath( xmlText );
        applyLoadedTree( std::move( next ) );
        return {};
    }

    void BehaviorTreeEditModel::applyLoadedTree( BehaviorTreeEditModel&& next ) noexcept
    {
        _listNode = std::move( next._listNode );
        _rootID   = next._rootID;
        _nextID   = next._nextID;
        _baseID   = std::move( next._baseID );
        _editState.reset();     // 고른 번호는 옛 트리의 것이다
        markStructureChanged(); // `next` 의 세대는 받지 않는다 — 이 모델의 번호만 늘어야 지난 캐시와 겹치지 않는다
    }

    expected<ReadResult, string> BehaviorTreeEditModel::readDocument( string_view path, BehaviorTreeEditModel& outStaged, string& outStatus ) const
    {
        if ( path.empty() )
            return ReadResult::Missing; // 연 문서가 없다 — 빈 트리
        const optional<DiskPath> diskPath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( path );
        string                   text;
        if ( diskPath.has_value() == false || FileUtil::readTextFile( *diskPath, text ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "BehaviorTreePanel.BehaviorTreeFileCould", "Behavior tree file '%#' could not be read", path );
            return unexpected( SW_LOCKEY( "EdPlugin", "BTreeReadFailed" ) );
        }
        const expected<void> parsed = outStaged.parse( text );
        if ( parsed.has_value() == false )
        {
            // 읽지 못한 파일은 덮어쓰지 않도록 저장을 막는다(`Invalid`).
            SW_LOG_ERROR_ID( "BehaviorTreePanel.BehaviorTreeFileCould2", "Behavior tree file '%#' could not be opened: %#", path, parsed.error() );
            return unexpected( StringUtil::toString( parsed.error() ) );
        }
        outStatus = SW_LOCKEY( "EdPlugin", "BTreeLoaded" );
        return ReadResult::Read;
    }

    expected<string> BehaviorTreeEditModel::makeSaveText() const
    {
        string fullText = write();
        if ( _baseID.empty() )
            return fullText;
        string                parentText;
        BehaviorTreeEditModel parent;
        if ( AssetIO::readTextAsset( AssetID{ _baseID }, parentText ) == false || parent.parse( parentText ).has_value() == false )
            return unexpected( Error{ Error::Type::NotFound, "The base tree could not be read - not saved", _baseID } );
        string               deltaText;
        const expected<void> delta = AssetSaveUtil::makeCheckedDelta( fullText, parent.write(), DataInheritanceSchema::makeBehaviorTree(), _baseID, []( const string& text )
        {
            BehaviorTreeEditModel reread;
            return reread.parse( text ).has_value() ? reread.write() : string{};
        }, deltaText );
        if ( delta.has_value() == false )
            return unexpected( Error{ Error::Type::Unsupported, "Not saved: the edit cannot be written as a difference from the base (or a node without an id changed)", delta.error() } );
        return deltaText;
    }

    bool BehaviorTreeEditModel::saveDocument( AssetWriter& writer, const string_view assetPath, const DiskPath& diskPath )
    {
        vector<EditorGraphNodeIssue> listIssue;
        collectNodeIssues( listIssue );
        if ( listIssue.empty() == false )
            SW_LOG_WARNING_ID( "BehaviorTreePanel.SavingBehaviorTreeProblems", "Saving behavior tree '%#' with %# problems - the game will not load it until they are fixed", assetPath, listIssue.size() );
        const expected<string> saveText = makeSaveText(); // 변형(`_base`)은 부모와의 차이로 쓴다
        if ( saveText.has_value() == false )
        {
            _status = StringUtil::toString( saveText.error() );
            SW_LOG_ERROR_ID( "BehaviorTreePanel.BehaviorTreeVariantNotSaved", "Behavior tree '%#' was not saved: %#", assetPath, saveText.error() );
            return false;
        }
        const string           completeText = write(); // 차이(`_base`)면 부모와 같은 칸을 뺐다 — 펼친 글이 짝이다
        const AssetWriteResult saved        = writer.save( diskPath, [&saveText, &completeText]( const AbsolutePath& writable )
        { return AssetSaveUtil::saveText( writable, AssetSaveUtil::SaveText::makeWithComplete( *saveText, completeText ) ); } );
        if ( saved == AssetWriteResult::Refused )
        {
            _status = SW_LOCKEY( "EdPlugin", "BTreeNotSavedRefused" );
            return false; // 문이 이미 알렸다
        }
        if ( saved == AssetWriteResult::Failed )
        {
            _status = SW_LOCKEY( "EdPlugin", "BTreeWriteFailed" );
            SW_LOG_ERROR_ID( "BehaviorTreePanel.BehaviorTreeFileCould3", "Behavior tree file '%#' could not be written", diskPath.c_str() );
            return false;
        }
        _status = listIssue.empty() ? SW_LOCKEY( "EdPlugin", "BTreeSaved" ) : SW_LOCKEY( "EdPlugin", "BTreeSavedWithProblems" );
        return true;
    }

    bool BehaviorTreeEditModel::applyText( const string_view text )
    {
        string               baseID = _baseID; // 되돌리기 글은 펼친 한 벌이라 부모가 없다
        const expected<void> parsed = parseTree( text, true );
        if ( parsed.has_value() == false )
        {
            // 되돌리기 글은 이 모델이 쓴 XML 이다. 읽지 못하면 결함이므로 알리고 지금 트리를 둔다.
            SW_LOG_WARNING_ID( "BehaviorTreePanel.BehaviorTreeUndoSnapshot", "Behavior tree undo snapshot could not be read: %#", parsed.error() );
            return false;
        }
        _baseID = std::move( baseID );
        return true;
    }

    void BehaviorTreeEditModel::markStructureChanged()
    {
        ++_generation;
        ++_structureGeneration;
    }

    void BehaviorTreeEditModel::followCanvasSelection( const uint32 id )
    {
        if ( _editState.hasPendingPlacement() == false )
            _editState.selectNode( find( id ) != nullptr ? id : kNoNode );
    }

    optional<EditorGraphPinInfo> BehaviorTreeEditModel::findPin( const uint32 pinID ) const
    {
        const Node* pNode = find( kPinCode.decodeNodeID( pinID ) );
        if ( pNode == nullptr )
            return nullopt;
        const bool bOutput = kPinCode.decodeSlot( pinID ) == kOutputSlot;
        if ( bOutput && BehaviorTree::canHaveChild( pNode->_type ) == false )
            return nullopt; // 자식을 못 갖는 노드에는 나가는 핀이 없다
        return EditorGraphPinInfo{ 0, bOutput == false };
    }

    void BehaviorTreeEditModel::connectPins( const uint32 fromPin, const uint32 toPin )
    {
        if ( reparent( kPinCode.decodeNodeID( toPin ), kPinCode.decodeNodeID( fromPin ) ) == false )
            _status = SW_LOCKEY( "EdPlugin", "BTreeLinkNotAllowed" );
    }

    void BehaviorTreeEditModel::rejectLinkRemoval()
    {
        _status = SW_LOCKEY( "EdPlugin", "BTreeLinkNotDeletable" );
    }

    vector<EditorGraphNodePlacement> BehaviorTreeEditModel::computeLayout() const
    {
        vector<EditorGraphNodePlacement> listPlacement;
        listPlacement.reserve( _listNode.size() );
        float32 nextRow = 0.0f;
        (void)placeSubtree( _rootID, 0, nextRow, listPlacement ); // 반환은 부모 줄 계산용이라 루트에서는 쓸 곳이 없다
        return listPlacement;
    }

    float32 BehaviorTreeEditModel::placeSubtree( const uint32 id, const uint32 depth, float32& inoutNextRow, vector<EditorGraphNodePlacement>& inoutListPlacement ) const
    {
        using Internal    = BehaviorTreeEditModelInternal;
        const Node* pNode = find( id );
        if ( pNode == nullptr )
            return 0.0f;
        float32 row = inoutNextRow;
        if ( pNode->_listChild.empty() )
        {
            inoutNextRow += 1.0f;
        }
        else
        {
            const float32 firstRow = placeSubtree( pNode->_listChild.front(), depth + 1, inoutNextRow, inoutListPlacement );
            float32       lastRow  = firstRow;
            for ( size_t index = 1; index < pNode->_listChild.size(); ++index )
            {
                lastRow = placeSubtree( pNode->_listChild[index], depth + 1, inoutNextRow, inoutListPlacement );
            }
            row = ( firstRow + lastRow ) * 0.5f; // 부모는 첫 자식과 끝 자식의 가운데다
        }
        inoutListPlacement.push_back( EditorGraphNodePlacement{
            id, float2{ static_cast<float32>( depth ) * Internal::kColumnSpacing, row * Internal::kRowSpacing }
        } );
        return row;
    }

    optional<BehaviorTreeEditModel::Fragment> BehaviorTreeEditModel::copyFragment( vector<uint32>& inoutListNodeID ) const
    {
        const uint32 targetID = inoutListNodeID.empty() ? kNoNode : inoutListNodeID.front(); // 여럿 골랐으면 첫 노드의 하위 트리다
        inoutListNodeID.clear();
        if ( find( targetID ) == nullptr )
            return nullopt;
        inoutListNodeID.push_back( targetID );
        return Fragment{ targetID, writeSubtree( targetID ) };
    }

    void BehaviorTreeEditModel::insertFragment( const Fragment& fragment, const EditorGraphEditCommand command, const float2& /*offset*/ )
    {
        const bool bNeedsParent = command != EditorGraphEditCommand::Duplicate && _rootID != kNoNode; // 복제는 원본의 부모 아래에 놓인다
        if ( bNeedsParent && getSelectedID() == kNoNode )
        {
            _status = SW_LOCKEY( "EdPlugin", "BTreeSelectParentFirst" );
            return;
        }
        const uint32           parentID = _rootID != kNoNode ? getSelectedID() : kNoNode;
        const expected<uint32> added    = command == EditorGraphEditCommand::Duplicate ? duplicateSubtree( fragment._sourceID ) : pasteSubtree( parentID, fragment._text, constant::InvalidIndex::kInt32 );
        if ( added.has_value() == false )
            _status = StringUtil::toString( added.error() );
    }

    void BehaviorTreeEditModel::addNodeToSelection( const BehaviorNodeType type )
    {
        if ( _rootID != kNoNode && getSelectedID() == kNoNode )
        {
            _status = SW_LOCKEY( "EdPlugin", "BTreeSelectParentFirst" );
            return;
        }
        if ( addNode( _rootID != kNoNode ? getSelectedID() : kNoNode, type ).has_value() == false )
            _status = SW_LOCKEY( "EdPlugin", "BTreeNodeCannotTakeChild" );
    }

    void BehaviorTreeEditModel::writeNode( uint32 id, const XMLNode& parentXML ) const
    {
        const Node* pNode = find( id );
        if ( pNode == nullptr )
            return;
        const XMLNode xml = parentXML.appendChild( EnumNameCache::getEnumName( pNode->_type ) );
        BehaviorTreeXML::writeNodeProperties( xml, *pNode );
        for ( const uint32 childID : pNode->_listChild )
        {
            writeNode( childID, xml );
        }
    }

    string BehaviorTreeEditModel::writeSubtree( uint32 id ) const
    {
        XMLDocument   document;
        const XMLNode root = document.appendRoot( BehaviorTreeAsset::kXMLRootName );
        if ( find( id ) != nullptr )
            writeNode( id, root );
        return document.saveToString();
    }

    uint32 BehaviorTreeEditModel::graftSubtree( const BehaviorTreeEditModel& source, uint32 sourceID, uint32 parentID )
    {
        const Node* pSource = source.find( sourceID );
        Node        copy    = *pSource;
        copy._id            = _nextID++;
        copy._parent        = parentID;
        copy._listChild.clear();
        const uint32 newID = copy._id;
        _listNode.push_back( std::move( copy ) );
        markStructureChanged();
        for ( const uint32 childID : pSource->_listChild )
        {
            const uint32 newChildID = graftSubtree( source, childID, newID );
            findMutable( newID )->_listChild.push_back( newChildID ); // push_back 이 포인터를 무효로 하므로 매번 다시 찾는다
        }
        return newID;
    }

    expected<uint32> BehaviorTreeEditModel::graftText( uint32 parentID, string_view xmlText, int32 insertIndex, bool bOwnText )
    {
        BehaviorTreeEditModel pasted;
        const expected<void>  parsed = pasted.parseTree( xmlText, bOwnText );
        if ( parsed.has_value() == false )
            return unexpected( parsed.error() );
        if ( pasted._rootID == kNoNode )
            return unexpected( Error{ Error::Type::InvalidArgument, "There is no node to paste" } );
        if ( parentID == kNoNode )
        {
            if ( _rootID != kNoNode )
                return unexpected( Error{ Error::Type::AlreadyExists, "The tree already has a root - select the parent node to paste under" } );
            _rootID = graftSubtree( pasted, pasted._rootID, kNoNode );
            return _rootID;
        }
        const Node* pParent = find( parentID );
        if ( pParent == nullptr || canHoldChild( *pParent ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "That node cannot take a child here (a leaf, or a decorator that already has one)" } );
        if ( BehaviorTreeNames::kDepthLimits.allowsDepth( getDepth( parentID ) + 1 + pasted.getSubtreeHeight( pasted._rootID ) ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "Pasting there would pass the depth limit" } );
        const uint32    newID     = graftSubtree( pasted, pasted._rootID, parentID );
        vector<uint32>& listChild = findMutable( parentID )->_listChild;
        const bool      bAppend   = insertIndex < 0 || static_cast<size_t>( insertIndex ) >= listChild.size();
        listChild.insert( bAppend ? listChild.end() : listChild.begin() + insertIndex, newID );
        return newID;
    }

    expected<uint32> BehaviorTreeEditModel::graftCopy( uint32 id )
    {
        const Node* pNode   = find( id );
        const Node* pParent = pNode != nullptr ? find( pNode->_parent ) : nullptr;
        if ( pParent == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "The root cannot be duplicated - a tree has one root" } );
        const optional<int32> index = VectorUtil::findIndex<int32>( pParent->_listChild, id );
        if ( index.has_value() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "The node is missing from its parent's child list" } );
        return graftText( pParent->_id, writeSubtree( id ), *index + 1, true );
    }

    string BehaviorTreeEditModel::write() const
    {
        XMLDocument   document;
        const XMLNode root = document.appendRoot( BehaviorTreeAsset::kXMLRootName );
        if ( _rootID != kNoNode )
            writeNode( _rootID, root );
        return document.saveToString();
    }

    // 편집 연산 — 성공하면 모델이 정한 되돌리기 이름으로 알린다(감사 E-16). View 는 연산만 부른다.
    template <typename TMutate>
    auto BehaviorTreeEditModel::edit( const utf8* pLabel, TMutate&& mutate ) -> decltype( mutate() )
    {
        auto result = getEditRecorder().edit( pLabel, std::forward<TMutate>( mutate ) );
        if ( static_cast<bool>( result ) )
            _status.clear();
        return result;
    }

    void BehaviorTreeEditModel::selectAdded( const expected<uint32>& added )
    {
        if ( added.has_value() )
            _editState.selectOnNextFrame( *added );
    }

    expected<uint32> BehaviorTreeEditModel::addNode( uint32 parentID, BehaviorNodeType type )
    {
        expected<uint32> added = edit( "Add Behavior Node", [&]
        { return addNodeWithoutNotify( parentID, type ); } );
        selectAdded( added );
        return added;
    }

    bool BehaviorTreeEditModel::removeNodes( const vector<uint32>& listID )
    {
        return edit( "Delete Behavior Node", [&]
        {
            bool bRemoved = false;
            for ( const uint32 id : listID )
            {
                bRemoved = removeNodeWithoutNotify( id ) || bRemoved;
            }
            if ( find( getSelectedID() ) == nullptr )
                _editState.clearSelection();
            return bRemoved;
        } );
    }

    bool BehaviorTreeEditModel::moveChild( uint32 id, int32 delta )
    {
        return edit( "Move Behavior Node", [&]
        { return shiftChild( id, delta ); } );
    }

    bool BehaviorTreeEditModel::reparent( uint32 id, uint32 newParentID )
    {
        return edit( "Reparent Behavior Node", [&]
        { return moveUnderParent( id, newParentID ); } );
    }

    expected<uint32> BehaviorTreeEditModel::pasteSubtree( uint32 parentID, string_view xmlText, int32 insertIndex )
    {
        expected<uint32> added = edit( "Paste Behavior Subtree", [&]
        { return graftText( parentID, xmlText, insertIndex, false ); } );
        selectAdded( added );
        return added;
    }

    expected<uint32> BehaviorTreeEditModel::duplicateSubtree( uint32 id )
    {
        expected<uint32> added = edit( "Duplicate Behavior Subtree", [&]
        { return graftCopy( id ); } );
        selectAdded( added );
        return added;
    }

    bool BehaviorTreeEditModel::setNodeName( uint32 id, string_view name )
    {
        return edit( "Edit Behavior Node", [&]
        {
            Node* const pNode = findMutable( id );
            if ( pNode == nullptr || pNode->_name == name )
                return false;
            pNode->_name = string{ name };
            return true;
        } );
    }

    bool BehaviorTreeEditModel::setNodeInheritID( uint32 id, string_view inheritID )
    {
        return edit( "Edit Behavior Node", [&]
        {
            Node* const pNode = findMutable( id );
            if ( pNode == nullptr || pNode->_inheritID == inheritID )
                return false;
            pNode->_inheritID = string{ inheritID };
            return true;
        } );
    }

    bool BehaviorTreeEditModel::selectNodeTask( uint32 id, string_view task )
    {
        return edit( "Edit Behavior Node", [&]
        {
            Node* const pNode = findMutable( id );
            if ( pNode == nullptr )
                return false;
            BehaviorTreeEditModelInternal::selectTask( *pNode, task );
            return true;
        } );
    }

    void BehaviorTreeEditModel::commitNodeParams( uint32 id )
    {
        if ( find( id ) == nullptr )
            return;
        ++_generation;                                          // 그리드가 제자리에서 고쳤다(`findForEdit`) — 이 줄이 고친 시점이다
        getEditRecorder().notifyEdited( "Edit Behavior Node" ); // 칸 그리드가 노드의 칸 인스턴스를 고쳤다 — 연속 편집은 상호작용 구간 하나라 한 번의 되돌리기다
        _status.clear();
    }
} // namespace sw::editor
