#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickGraphEditModel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/NameHashCollisionMap.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Reflection/InstancedStruct.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        // 컴포넌트는 저장 목록을 getter 없이 비공개로 둔다. 여기서만 읽고 쓰며, 쓴 뒤에는 인스펙터가 속성을 고친 것과 같은 알림(`onPropertyChanged`)으로 회로를 다시 짓는다.
        template <typename TName>
        constexpr UnboundPrivateField kGimmickField{};
        template <>
        constexpr PrivateField<&GimmickComponent::_listNode> kGimmickField<struct ListNode>{};
        template <>
        constexpr PrivateField<&GimmickComponent::_listNodeTarget> kGimmickField<struct ListNodeTarget>{};
        template <>
        constexpr PrivateField<&GimmickComponent::_listWire> kGimmickField<struct ListWire>{};
        template <>
        constexpr PrivateField<&GimmickComponent::_listComment> kGimmickField<struct ListComment>{};
        template <>
        constexpr PrivateField<&GimmickComponent::_contentRevision> kGimmickField<struct ContentRevision>{};

        struct GimmickGraphEditModelInternal
        {
            static constexpr float32 kColumnWidth = 260.0f; ///< 층 사이 가로 간격(96 DPI 기준 캔버스 좌표)
            static constexpr float32 kRowHeight   = 150.0f;

            /** @brief 겨누는 창의 선택에서 회로를 가진 첫 오브젝트의 회로입니다. 고른 오브젝트의 컴포넌트를 고치는 창이라 미리보기 창의 오브젝트도 편집한다. */
            [[nodiscard]] static GimmickComponent* findSelectedCircuit()
            {
                const EditorSelectionSubsystem* pSelection = EditorFocusUtil::getFocusedSelection();
                GameObject* const               pObject    = pSelection != nullptr ? pSelection->findSelectedCandidate( []( const GameObject& object )
                { return object.getComponent<GimmickComponent>() != nullptr; } )
                                                                                   : nullptr;
                return pObject != nullptr ? pObject->getComponent<GimmickComponent>() : nullptr;
            }

            [[nodiscard]] static GimmickGraphDesc readCircuit( const GimmickComponent& component )
            {
                return GimmickGraphDesc{ kGimmickField<ListNode>.read( component ), kGimmickField<ListNodeTarget>.read( component ), kGimmickField<ListWire>.read( component ),
                                         kGimmickField<ListComment>.read( component ) };
            }

            [[nodiscard]] static string makePortReference( const GimmickGraph::Node& node, string_view port )
            {
                StringBuilder<constant::buffer::kMax128> text;
                text.appendFormat( "%#.%#", node._name.c_str(), port );
                return text.toString();
            }

            /** @brief @p uniqueUsed 에 없는 `<종류>_<n>` 이름입니다. */
            [[nodiscard]] static hashed_string makeUniqueName( const hashed_string& type, const unordered_set<hashed_string>& uniqueUsed )
            {
                string base = type.c_str();
                if ( base.empty() == false )
                    base[0] = static_cast<utf8>( CharUtil::toLower( base[0] ) );
                for ( int32 serial = 1;; ++serial )
                {
                    StringBuilder<constant::buffer::kMax128> candidate;
                    candidate.appendFormat( "%#_%#", base, serial );
                    const hashed_string name( candidate.view() );
                    if ( ContainerUtil::contains( uniqueUsed, name ) == false )
                        return name;
                }
            }

            /** @brief 노드 @p nodeID(0 은 회로 전체)의 문제 하나를 적습니다. */
            static void addIssue( ValidationContext& context, const uint32 nodeID, const string_view message )
            {
                context.setSource( static_cast<uint64>( nodeID ), context.getSourceLabel() );
                context.addError( "GimmickEdit.Issue", "%#", message );
            }

            /** @brief 매개변수 이름 목록에서 @p name 의 자리입니다(대소문자 무시). */
            static optional<size_t> findParamIndex( const vector<string>& listName, string_view name )
            {
                return VectorUtil::findIndexIf( listName, [name]( const string& paramName )
                { return StringUtil::equals( paramName, name, TextCase::IgnoreCase ); } );
            }

            /** @brief "a=1; b=2" 를 이름과 값 쌍으로 나눕니다. 이름 없는 조각은 건너뜁니다. */
            static void parseParams( string_view params, vector<string>& outListName, vector<string>& outListValue )
            {
                outListName.clear();
                outListValue.clear();
                for ( const string_view pair : InstancedStructText::splitList( params, ';' ) )
                {
                    string_view name;
                    string_view value;
                    if ( StringUtil::trySplitKeyValue( pair, name, value ) == false )
                        continue; // 이름 없는 조각은 검증이 알린다(`collectIssues`). 값은 따옴표째 둔다 — `formatParams` 가 그대로 되써 글이 돌아온다
                    outListName.push_back( string( name ) );
                    outListValue.push_back( string( value ) );
                }
            }

            /** @brief 이름과 값 쌍을 "a=1; b=2" 로 잇습니다. */
            static string formatParams( const vector<string>& listName, const vector<string>& listValue )
            {
                StringBuilder<constant::buffer::kMax512> result;
                for ( size_t index = 0; index < listName.size() && index < listValue.size(); ++index )
                {
                    result.appendFormat( "%#%#=%#", index > 0 ? "; " : "", listName[index], listValue[index] );
                }
                return result.toString();
            }
        };
    } // namespace

    string GimmickGraphDesc::toXML() const
    {
        return XMLSerializer::serialize( this, *StaticType() );
    }

    GimmickGraph GimmickGraph::fromDesc( const GimmickGraphDesc& desc, const unordered_map<hashed_string, uint32>& mapKnownID, uint32 nextNodeID )
    {
        GimmickGraph graph;
        graph._listComment                           = desc._listComment;
        bool                                 bPlaced = false;
        unordered_map<hashed_string, uint32> mapIDByName;
        for ( size_t index = 0; index < desc._listNode.size(); ++index )
        {
            const GimmickNodeDesc& nodeDesc = desc._listNode[index];
            const auto             knownID  = mapKnownID.find( nodeDesc._id );
            const bool             bKnown   = knownID != mapKnownID.end() && ContainerUtil::contains( mapIDByName, nodeDesc._id ) == false;
            Node                   node;
            node._name     = nodeDesc._id;
            node._type     = nodeDesc._type;
            node._params   = nodeDesc._params;
            node._target   = index < desc._listNodeTarget.size() ? desc._listNodeTarget[index] : GameObjectHandle{};
            node._position = nodeDesc._editorPosition;
            node._id       = bKnown ? knownID->second : nextNodeID++;
            bPlaced        = bPlaced || node._position._x != 0.0f || node._position._y != 0.0f;
            mapIDByName.emplace( node._name, node._id ); // 겹친 이름은 첫 노드가 남는다
            graph._listNode.push_back( std::move( node ) );
        }
        uint32 nextWireID{ 1 };
        for ( const GimmickWireDesc& wireDesc : desc._listWire )
        {
            hashed_string fromNode;
            hashed_string fromPort;
            hashed_string toNode;
            hashed_string toPort;
            const bool    bParsed = GimmickDef::splitPortReference( wireDesc._from, fromNode, fromPort ) && GimmickDef::splitPortReference( wireDesc._to, toNode, toPort );
            const auto    fromID  = bParsed ? mapIDByName.find( fromNode ) : mapIDByName.end();
            const auto    toID    = bParsed ? mapIDByName.find( toNode ) : mapIDByName.end();
            if ( fromID == mapIDByName.end() || toID == mapIDByName.end() )
            {
                graph._listOrphanWire.push_back( wireDesc ); // 끝을 못 찾은 배선은 버리지 않고 들고 있다가 그대로 쓴다
                continue;
            }
            Wire wire;
            wire._fromPort = fromPort.c_str();
            wire._toPort   = toPort.c_str();
            wire._fromNode = fromID->second;
            wire._toNode   = toID->second;
            wire._id       = nextWireID++;
            wire._bInvert  = wireDesc._bInvert;
            graph._listLink.push_back( std::move( wire ) );
        }
        if ( bPlaced == false )
            graph.layoutNodes();
        return graph;
    }

    GimmickGraphDesc GimmickGraph::makeDesc() const
    {
        GimmickGraphDesc desc;
        desc._listComment = _listComment;
        desc._listNode.reserve( _listNode.size() );
        desc._listNodeTarget.reserve( _listNode.size() );
        unordered_map<uint32, uint32> mapIndexByID; // 배선마다 노드를 선형으로 찾지 않는다
        for ( const Node& node : _listNode )
        {
            GimmickNodeDesc nodeDesc;
            nodeDesc._id             = node._name;
            nodeDesc._type           = node._type;
            nodeDesc._params         = node._params;
            nodeDesc._editorPosition = node._position;
            mapIndexByID.emplace( node._id, static_cast<uint32>( desc._listNode.size() ) );
            desc._listNode.push_back( std::move( nodeDesc ) );
            desc._listNodeTarget.push_back( node._target );
        }
        desc._listWire.reserve( _listLink.size() + _listOrphanWire.size() );
        for ( const Wire& wire : _listLink )
        {
            GimmickWireDesc wireDesc;
            wireDesc._from    = GimmickGraphEditModelInternal::makePortReference( _listNode[mapIndexByID.find( wire._fromNode )->second], wire._fromPort );
            wireDesc._to      = GimmickGraphEditModelInternal::makePortReference( _listNode[mapIndexByID.find( wire._toNode )->second], wire._toPort );
            wireDesc._bInvert = wire._bInvert;
            desc._listWire.push_back( std::move( wireDesc ) );
        }
        for ( const GimmickWireDesc& orphan : _listOrphanWire )
        {
            desc._listWire.push_back( orphan );
        }
        return desc;
    }

    void GimmickGraph::layoutNodes()
    {
        const size_t                  nodeCount = _listNode.size();
        vector<int32>                 listLevel( nodeCount, 0 );
        unordered_map<uint32, uint32> mapIndexByID;
        for ( size_t index = 0; index < nodeCount; ++index )
        {
            mapIndexByID.emplace( _listNode[index]._id, static_cast<uint32>( index ) );
        }
        // 배선 끝의 자리는 패스마다 다시 찾지 않고 한 번만 찾는다
        vector<uint32> listFromIndex;
        vector<uint32> listToIndex;
        for ( const Wire& wire : _listLink )
        {
            listFromIndex.push_back( mapIndexByID.find( wire._fromNode )->second );
            listToIndex.push_back( mapIndexByID.find( wire._toNode )->second );
        }
        // 층 = 출력에서 입력으로 가는 가장 긴 길이. 순환은 노드 수만큼만 돌아서 끊는다
        for ( size_t pass = 0; pass < nodeCount; ++pass )
        {
            bool bChanged = false;
            for ( size_t wireIndex = 0; wireIndex < listFromIndex.size(); ++wireIndex )
            {
                const uint32 fromIndex = listFromIndex[wireIndex];
                const uint32 toIndex   = listToIndex[wireIndex];
                if ( fromIndex == toIndex )
                    continue;
                const int32 wanted = listLevel[fromIndex] + 1;
                if ( listLevel[toIndex] < wanted && wanted < static_cast<int32>( nodeCount ) )
                {
                    listLevel[toIndex] = wanted;
                    bChanged           = true;
                }
            }
            if ( bChanged == false )
                break;
        }
        vector<int32> listRowOfLevel;
        for ( size_t index = 0; index < nodeCount; ++index )
        {
            const size_t level = static_cast<size_t>( listLevel[index] );
            if ( listRowOfLevel.size() <= level )
                listRowOfLevel.resize( level + 1, 0 );
            _listNode[index]._position = float2{ static_cast<float32>( level ) * GimmickGraphEditModelInternal::kColumnWidth,
                                                 static_cast<float32>( listRowOfLevel[level] ) * GimmickGraphEditModelInternal::kRowHeight };
            ++listRowOfLevel[level];
        }
    }

    GimmickGraphEditModel::GimmickGraphEditModel( const GimmickNodeRegistry& registry )
        : _pRegistry{ &registry }
        , _pSceneRecorder{ make_unique<DocumentEditRecorder>( SW_DELEGATE_METHOD( DocumentEditRecorder::RecordDelegate, &GimmickGraphEditModel::commitToScene, this ) ) }
        , _ownerHandle{}
        , _ownerScene{}
        , _seenRevision{}
        , _committedText{}
        , _clipboardType{}
    {
        setDocumentEditRecorder( *_pSceneRecorder );
    }

    GimmickGraphEditModel::~GimmickGraphEditModel() = default;

    GimmickSyncResult GimmickGraphEditModel::sync()
    {
        // 선택에 회로가 없으면 보던 회로를 이어서 본다 - 대상 오브젝트를 고르려고 다른 오브젝트를 고른 경우다
        const GimmickComponent* pCircuit = GimmickGraphEditModelInternal::findSelectedCircuit();
        if ( pCircuit == nullptr )
            pCircuit = findHeldCircuit();
        if ( pCircuit == nullptr )
        {
            _ownerHandle = GameObjectHandle{};
            _ownerScene.reset();
            _committedText.clear();
            (void)_editState.takePendingEdit(); // 쓸 회로가 없다
            return GimmickSyncResult::NoCircuit;
        }

        const GameObject&        owner    = pCircuit->getOwner();
        const optional<SceneKey> sceneKey = EditorSubsystem::getSubsystem<SceneSubsystem>().findSceneKeyOf( owner.getManager() );
        const IdentityToken&     revision = kGimmickField<ContentRevision>.read( *pCircuit );
        if ( owner.getHandle() != _ownerHandle || sceneKey != _ownerScene )
        {
            _ownerHandle = owner.getHandle();
            _ownerScene  = sceneKey;
            _committedText.clear();
            StringBuilder<constant::buffer::kMax64> clipboardType;
            clipboardType.appendFormat( "GimmickGraph:%#:%#", sceneKey.has_value() ? sceneKey->getPreviewKey() : 0u, _ownerHandle.value() );
            _clipboardType = clipboardType.toString();
        }
        else if ( revision == _seenRevision )
        {
            return GimmickSyncResult::Unchanged;
        }
        _seenRevision = revision;
        // 판은 상태 쓰기처럼 목록을 안 바꾸는 알림에도 바뀐다. 내용이 같으면 다시 읽지 않아 끌던 배치를 잃지 않는다.
        string text = GimmickGraphEditModelInternal::readCircuit( *pCircuit ).toXML();
        if ( text == _committedText )
            return GimmickSyncResult::Unchanged;
        (void)loadDocument( {} ); // 회로를 방금 찾았으니 지지 않는다
        _committedText = std::move( text );
        return GimmickSyncResult::Reloaded;
    }

    expected<ReadResult, string> GimmickGraphEditModel::readDocument( const string_view /*path*/, GimmickGraph& outStaged, string& /*outStatus*/ ) const
    {
        const GimmickComponent* const pCircuit = findHeldCircuit();
        if ( pCircuit == nullptr )
            return unexpected( string{ "The gimmick circuit is gone" } );
        // 같은 회로를 다시 읽을 때만 id 를 이어 받는다. 다른 회로의 노드가 옛 id 를 받으면 캔버스에 남은 고름이 엉뚱한 노드로 옮겨 간다.
        unordered_map<hashed_string, uint32> mapKnownID;
        if ( _committedText.empty() == false )
        {
            for ( const GimmickGraph::Node& node : _graph._listNode )
            {
                mapKnownID.emplace( node._name, node._id );
            }
        }
        outStaged = GimmickGraph::fromDesc( GimmickGraphEditModelInternal::readCircuit( *pCircuit ), mapKnownID, computeNextNodeID() );
        return ReadResult::Read;
    }

    void GimmickGraphEditModel::applyDocument( const string_view /*path*/, GimmickGraph&& staged, ReadResult /*result*/ ) noexcept
    {
        (void)_editState.takePendingEdit(); // 옛 내용의 배치다
        acceptGraph( std::move( staged ) );
    }

    bool GimmickGraphEditModel::readSnapshot( const string_view text, GimmickGraph& outGraph ) const
    {
        GimmickGraphDesc desc;
        if ( XMLSerializer::deserialize( &desc, *GimmickGraphDesc::StaticType(), text ).isRead() == false )
            return false;
        outGraph = GimmickGraph::fromDesc( desc, {}, 1 );
        return true;
    }

    void GimmickGraphEditModel::applyNodeRules( GimmickGraph& inoutGraph ) const
    {
        unordered_set<hashed_string> uniqueUsed;
        for ( const GimmickGraph::Node& node : inoutGraph._listNode )
        {
            uniqueUsed.insert( node._name );
        }
        unordered_set<hashed_string> uniqueSeen;
        for ( GimmickGraph::Node& node : inoutGraph._listNode )
        {
            if ( node._name.empty() == false && uniqueSeen.insert( node._name ).second )
                continue;
            node._name = GimmickGraphEditModelInternal::makeUniqueName( node._type, uniqueUsed );
            uniqueUsed.insert( node._name );
            uniqueSeen.insert( node._name );
        }
    }

    void GimmickGraphEditModel::setLinkEnds( GimmickGraph::Wire& inoutLink, const LinkEnds& ends ) const
    {
        inoutLink._fromNode = ends._fromNode;
        inoutLink._toNode   = ends._toNode;
    }

    const EditorGraphEditLabels& GimmickGraphEditModel::getEditLabels() const
    {
        static constexpr EditorGraphEditLabels kLabels{
            "Move Gimmick Nodes", "Paste Gimmick Nodes", "Duplicate Gimmick Nodes", "Remove Gimmick Node", "Remove Gimmick Wire",
            EnumArray<EditorGraphCommentEdit, const utf8*>::makeKeyed( {
                                                                        { EditorGraphCommentEdit::Add, "Add Gimmick Comment" },
                                                                        { EditorGraphCommentEdit::Rename, "Rename Gimmick Comment" },
                                                                        { EditorGraphCommentEdit::Move, "Move Gimmick Comment" },
                                                                        { EditorGraphCommentEdit::Delete, "Remove Gimmick Comment" },
                                                                        }
               )
        };
        return kLabels;
    }

    GameObject* GimmickGraphEditModel::findGameObject( const GameObjectHandle handle ) const
    {
        return _ownerScene.has_value() ? EditorSceneUtil::findObjectInScene( EditorSceneUtil::findSceneByKey( *_ownerScene ), handle ) : nullptr;
    }

    GimmickComponent* GimmickGraphEditModel::findHeldCircuit() const
    {
        GameObject* const pOwner = findGameObject( _ownerHandle );
        return pOwner != nullptr ? pOwner->getComponent<GimmickComponent>() : nullptr;
    }

    string GimmickGraphEditModel::getOwnerName() const
    {
        const GameObject* const pOwner = findGameObject( _ownerHandle );
        return pOwner != nullptr ? string{ pOwner->getName().c_str() } : string{};
    }

    bool GimmickGraphEditModel::tryGetObjectName( const GameObjectHandle handle, string& outName ) const
    {
        const GameObject* const pObject = findGameObject( handle );
        if ( pObject == nullptr )
            return false;
        outName = pObject->getName().c_str();
        return true;
    }

    bool GimmickGraphEditModel::publishEditWhenReleased( const bool bMouseDown )
    {
        const utf8* const pLabel = _editState.takePendingEdit();
        if ( pLabel == nullptr )
            return false;
        const EditorGraphEditLabels& labels  = getEditLabels();
        const bool                   bLayout = pLabel == labels._pMoveNode || pLabel == labels._arrComment[EditorGraphCommentEdit::Move];
        if ( bLayout && bMouseDown )
        {
            queueEdit( pLabel );
            return false;
        }
        EditorGraphEditState::notifyEdited( getEditRecorder(), pLabel );
        return true;
    }

    void GimmickGraphEditModel::commitToScene( const string_view label )
    {
        GimmickGraphDesc desc = _graph.makeDesc();
        string           text = desc.toXML();
        if ( text == _committedText )
            return; // 끌었다가 제자리에 놓았다
        GimmickComponent* const pCircuit = findHeldCircuit();
        if ( pCircuit == nullptr )
        {
            _status = SW_LOCKEY( "EdPlugin", "CouldNotWriteTheCircuitProperties" );
            return;
        }
        EditorTransaction transaction;
        (void)transaction.modify( &pCircuit->getOwner(), label, [pCircuit, &desc]
        {
            kGimmickField<ListNode>.edit( *pCircuit )       = std::move( desc._listNode );
            kGimmickField<ListNodeTarget>.edit( *pCircuit ) = std::move( desc._listNodeTarget );
            kGimmickField<ListWire>.edit( *pCircuit )       = std::move( desc._listWire );
            kGimmickField<ListComment>.edit( *pCircuit )    = std::move( desc._listComment );
            pCircuit->onPropertyChanged( pCircuit->getTypeInfo()->requireCodeProperty( hashed_string( "_listNode" ) ).getPropertyName() );
            return true;
        } );
        _seenRevision  = kGimmickField<ContentRevision>.read( *pCircuit ); // 방금 쓴 내용이다 — 다음 `sync` 가 바깥 변경으로 읽지 않는다
        _committedText = std::move( text );
        _status        = string{ label };
        SW_LOG_INFO_ID( "GimmickGraph.Edited", "Logic circuit graph %#", label );
    }

    optional<uint32> GimmickGraphEditModel::addNode( const hashed_string& type, const float2& position )
    {
        if ( _pRegistry->findType( type ) == nullptr )
        {
            _status = StringUtil::toString( Error{ Error::Type::NotFound, "unknown gimmick node type", type.c_str() } );
            return nullopt;
        }
        GimmickGraph::Node node; // 이름은 노드 규칙(`applyNodeRules`)이 짓는다
        node._type          = type;
        node._position      = position;
        const uint32 nodeID = appendNode( std::move( node ) );
        queueEdit( "Add Gimmick Node" );
        return nodeID;
    }

    bool GimmickGraphEditModel::renameNode( const uint32 nodeID, const hashed_string& newName )
    {
        GimmickGraph::Node* const pNode = VectorUtil::findBy<&GimmickGraph::Node::_id>( _graph._listNode, nodeID );
        if ( pNode == nullptr )
            return false;
        if ( newName.empty() )
        {
            _status = StringUtil::toString( Error{ Error::Type::InvalidArgument, "Node id is empty" } );
            return false;
        }
        const GimmickGraph::Node* const pOther = VectorUtil::findBy<&GimmickGraph::Node::_name>( _graph._listNode, newName );
        if ( pOther != nullptr && pOther != pNode )
        {
            _status = StringUtil::toString( Error{ Error::Type::AlreadyExists, "Node id is already used by another node", newName.view() } );
            return false;
        }
        pNode->_name = newName;
        queueEdit( "Rename Gimmick Node" );
        return true;
    }

    bool GimmickGraphEditModel::setNodeParam( const uint32 nodeID, const string_view name, const string_view value )
    {
        GimmickGraph::Node* const pNode = VectorUtil::findBy<&GimmickGraph::Node::_id>( _graph._listNode, nodeID );
        if ( pNode == nullptr || name.empty() )
            return false;
        vector<string> listName;
        vector<string> listValue;
        GimmickGraphEditModelInternal::parseParams( pNode->_params, listName, listValue );
        const optional<size_t>       found      = GimmickGraphEditModelInternal::findParamIndex( listName, name );
        const GimmickNodeType* const pType      = findType( *pNode );
        const optional<uint32>       paramIndex = pType != nullptr ? pType->findParam( hashed_string( name ) ) : nullopt;
        const bool                   bAsset     = paramIndex.has_value() && pType->_listParam[*paramIndex]._type == GimmickParamType::Asset;
        if ( value.empty() )
        {
            if ( found.has_value() == false )
                return false;
            VectorUtil::removeAt( listName, *found );
            VectorUtil::removeAt( listValue, *found );
        }
        else
        {
            const size_t index = found.value_or( listName.size() );
            if ( found.has_value() == false )
            {
                listName.push_back( string( name ) );
                listValue.emplace_back();
            }
            listValue[index] = bAsset ? AssetIndex::makeIndexedReferenceText( value ) : string( value );
        }
        pNode->_params = GimmickGraphEditModelInternal::formatParams( listName, listValue );
        queueEdit( "Edit Gimmick Parameter" );
        return true;
    }

    bool GimmickGraphEditModel::setNodeTarget( const uint32 nodeID, const GameObjectHandle target )
    {
        GimmickGraph::Node* const pNode = VectorUtil::findBy<&GimmickGraph::Node::_id>( _graph._listNode, nodeID );
        if ( pNode == nullptr )
            return false;
        pNode->_target = target;
        queueEdit( "Set Gimmick Target" );
        return true;
    }

    bool GimmickGraphEditModel::setNodeTargetToSelection( const uint32 nodeID )
    {
        const EditorSelectionSubsystem* const pSelection = EditorFocusUtil::getFocusedSelection();
        const bool                            bSameScene = pSelection != nullptr && _ownerScene.has_value() && pSelection->getScene() == EditorSceneUtil::findSceneByKey( *_ownerScene );
        const GameObject* const               pObject    = bSameScene ? pSelection->findSelectedObject( []( const GameObject& )
        { return true; } )
                                                                      : nullptr;
        if ( pObject == nullptr )
        {
            _status = SW_LOCKEY( "EdPlugin", "SelectAnObjectInTheHierarchyFirst" );
            return false;
        }
        return setNodeTarget( nodeID, pObject->getHandle() );
    }

    optional<uint32> GimmickGraphEditModel::addWire( const uint32 fromNode, const string_view fromPort, const uint32 toNode, const string_view toPort )
    {
        const GimmickNodeType* const pFromType = findTypeByNodeID( fromNode );
        const GimmickNodeType* const pToType   = findTypeByNodeID( toNode );
        if ( pFromType == nullptr || pToType == nullptr )
        {
            _status = StringUtil::toString( Error{ Error::Type::NotFound, "The node is gone or its type is unknown" } );
            return nullopt;
        }
        if ( pFromType->findOutput( hashed_string( fromPort ) ).has_value() == false )
        {
            _status = StringUtil::toString( Error{ Error::Type::InvalidArgument, "The first end is not an output port of its node", fromPort } );
            return nullopt;
        }
        if ( pToType->findInput( hashed_string( toPort ) ).has_value() == false )
        {
            _status = StringUtil::toString( Error{ Error::Type::InvalidArgument, "The second end is not an input port of its node", toPort } );
            return nullopt;
        }
        for ( const GimmickGraph::Wire& wire : _graph._listLink )
        {
            const bool bWireExists = wire._fromNode == fromNode && wire._toNode == toNode && StringUtil::equals( wire._fromPort, fromPort, TextCase::IgnoreCase ) &&
                                     StringUtil::equals( wire._toPort, toPort, TextCase::IgnoreCase );
            if ( bWireExists )
            {
                _status = StringUtil::toString( Error{ Error::Type::AlreadyExists, "The wire already exists" } );
                return nullopt;
            }
        }
        GimmickGraph::Wire wire;
        wire._fromPort      = string( fromPort );
        wire._toPort        = string( toPort );
        wire._fromNode      = fromNode;
        wire._toNode        = toNode;
        wire._id            = computeNextLinkID();
        const uint32 wireID = wire._id;
        _graph._listLink.push_back( std::move( wire ) );
        queueEdit( "Add Gimmick Wire" );
        return wireID;
    }

    void GimmickGraphEditModel::connectPins( const uint32 fromPin, const uint32 toPin )
    {
        const hashed_string* const pFromPort = findPinPort( fromPin );
        const hashed_string* const pToPort   = findPinPort( toPin );
        if ( pFromPort != nullptr && pToPort != nullptr )
            (void)addWire( kPinCode.decodeNodeID( fromPin ), pFromPort->c_str(), kPinCode.decodeNodeID( toPin ), pToPort->c_str() );
    }

    bool GimmickGraphEditModel::setWireInvert( const uint32 wireID, const bool bInvert )
    {
        GimmickGraph::Wire* const pWire = VectorUtil::findBy<&GimmickGraph::Wire::_id>( _graph._listLink, wireID );
        if ( pWire == nullptr )
            return false;
        pWire->_bInvert = bInvert;
        queueEdit( "Invert Gimmick Wire" );
        return true;
    }

    void GimmickGraphEditModel::removeOrphanWires()
    {
        if ( _graph._listOrphanWire.empty() )
            return;
        _graph._listOrphanWire.clear();
        queueEdit( "Remove Broken Gimmick Wires" );
    }

    void GimmickGraphEditModel::autoLayout()
    {
        _graph.layoutNodes();
        queueEdit( getEditLabels()._pMoveNode );
    }

    float2 GimmickGraphEditModel::computeNewNodePosition() const
    {
        float32 lowestY = -GimmickGraphEditModelInternal::kRowHeight;
        for ( const GimmickGraph::Node& node : _graph._listNode )
        {
            lowestY = MathUtil::max( lowestY, node._position._y );
        }
        return float2{ 0.0f, lowestY + GimmickGraphEditModelInternal::kRowHeight };
    }

    const GimmickNodeType* GimmickGraphEditModel::findType( const GimmickGraph::Node& node ) const
    {
        return _pRegistry->findType( node._type );
    }

    const GimmickNodeType* GimmickGraphEditModel::findTypeByNodeID( const uint32 nodeID ) const
    {
        const optional<uint32> index = findNodeIndexByID( nodeID );
        return index.has_value() ? findType( _graph._listNode[*index] ) : nullptr;
    }

    string GimmickGraphEditModel::readParam( string_view params, const GimmickParamInfo& paramInfo )
    {
        vector<string> listName;
        vector<string> listValue;
        GimmickGraphEditModelInternal::parseParams( params, listName, listValue );
        const optional<size_t> found = GimmickGraphEditModelInternal::findParamIndex( listName, paramInfo._name.view() );
        if ( found.has_value() == false )
            return string();
        const string& written = listValue[*found];
        if ( paramInfo._type != GimmickParamType::Asset )
            return written;
        const expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( written ); // 매개변수 값은 참조 하나다
        return target.has_value() ? target->_path : written;
    }

    const hashed_string* GimmickGraphEditModel::findPinPort( const uint32 pinID ) const
    {
        const GimmickNodeType* const pType = findTypeByNodeID( kPinCode.decodeNodeID( pinID ) );
        if ( pType == nullptr )
            return nullptr;
        const uint32                 slot     = kPinCode.decodeSlot( pinID );
        const vector<hashed_string>& listPort = slot < kMaxPortCount ? pType->_listInput : pType->_listOutput;
        const size_t                 port     = static_cast<size_t>( slot % kMaxPortCount );
        return port < listPort.size() ? &listPort[port] : nullptr;
    }

    bool GimmickGraphEditModel::tryDecodePin( const uint32 pinID, bool& outbInput ) const
    {
        if ( findPinPort( pinID ) == nullptr )
            return false;
        outbInput = kPinCode.decodeSlot( pinID ) < kMaxPortCount;
        return true;
    }

    void GimmickGraphEditModel::validate( ValidationContext& context ) const
    {
        using Internal              = GimmickGraphEditModelInternal;
        const GimmickGraphDesc desc = _graph.makeDesc();
        GimmickDef             def;
        def.setSourceName( "GimmickGraph" );
        vector<string_view> listBadPair;
        for ( size_t index = 0; index < desc._listNode.size(); ++index )
        {
            const GimmickNodeDesc& node = desc._listNode[index];
            listBadPair.clear();
            def.addNode( node._id, node._type ).applyParamsText( node._params, listBadPair );
            for ( const string_view pair : listBadPair )
            {
                StringBuilder<constant::buffer::kMax256> message;
                message.appendFormat( "node '%#' has a parameter without name=value: '%#'", node._id.c_str(), pair );
                Internal::addIssue( context, _graph._listNode[index]._id, message.view() );
            }
        }
        for ( size_t index = 0; index < _graph._listLink.size(); ++index )
        {
            const GimmickWireDesc& wire = desc._listWire[index];      // 그 뒤는 고아 배선이다
            (void)def.addWire( wire._from, wire._to, wire._bInvert ); // 둘 다 "node.port" 모양이라 실패하지 않는다
        }
        ValidationContext circuitIssues;
        (void)Gimmick::validate( def, *_pRegistry, circuitIssues );
        NameHashCollisionMap<uint32, uint32> mapNodeHashToID; // 노드 이름 해시 → 노드 id
        // 뒤에서부터 넣어 겹친 이름은 첫 노드가 남는다. 해시 충돌은 `Gimmick::validate` 가 이미 문제로 적었다.
        for ( size_t index = _graph._listNode.size(); index > 0; --index )
        {
            const GimmickGraph::Node& node = _graph._listNode[index - 1];
            (void)mapNodeHashToID.assign( node._name.view(), node._name.getHash(), node._id );
        }
        for ( const ValidationIssue& issue : circuitIssues.getIssues() )
        {
            // 회로 검증은 노드 이름의 해시를 출처로 적는다(0 은 회로 전체) — 노드 id 로 바꾼다.
            const uint32* const pNodeID = issue._sourceID != 0 ? mapNodeHashToID.find( static_cast<uint32>( issue._sourceID ) ) : nullptr;
            Internal::addIssue( context, pNodeID != nullptr ? *pNodeID : EditorGraphEditState::kNoNode, issue._message );
        }
        for ( const GimmickWireDesc& orphan : _graph._listOrphanWire )
        {
            StringBuilder<constant::buffer::kMax256> message;
            message.appendFormat( "wire '%#' -> '%#' points at a node that does not exist", orphan._from, orphan._to );
            Internal::addIssue( context, EditorGraphEditState::kNoNode, message.view() );
        }
    }

    void GimmickGraphEditModel::collectNodeIssues( vector<EditorGraphNodeIssue>& outListIssue ) const
    {
        ValidationContext context;
        validate( context );
        outListIssue.clear();
        for ( const ValidationIssue& issue : context.getIssues() )
        {
            EditorGraphNodeIssue nodeIssue;
            nodeIssue._nodeID  = static_cast<uint32>( issue._sourceID );
            nodeIssue._message = issue._message;
            outListIssue.push_back( std::move( nodeIssue ) );
        }
    }
} // namespace sw::editor
