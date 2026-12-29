#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickGraphEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Hash/Hash.h"
#include "Core/String/Name/NameHashCollisionMap.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Reflection/InstancedStruct.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct GimmickGraphEditModelInternal
        {
            /** @brief 노드 @p nodeID(0 은 회로 전체)의 문제 하나를 적습니다. */
            static void addIssue( ValidationContext& context, const uint32 nodeID, const string_view message )
            {
                context.setSource( static_cast<uint64>( nodeID ), context.getSourceLabel() );
                context.addError( "GimmickEdit.Issue", "%#", message );
            }

            static constexpr float32 kColumnWidth = 260.0f; ///< 층 사이 가로 간격(96 DPI 기준 캔버스 좌표)
            static constexpr float32 kRowHeight   = 150.0f;

            /** @brief `_graphID` 오름차순 목록(노드 · 배선)에서 @p graphID 의 자리입니다. */
            template <typename TElement>
            static optional<uint32> findByGraphID( const vector<TElement>& list, const uint32 graphID )
            {
                const TElement* const pElement = VectorUtil::findSortedBy<&TElement::_graphID>( list, graphID );
                if ( pElement == nullptr )
                    return nullopt;
                return static_cast<uint32>( pElement - list.data() );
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

    GimmickGraphEditModel::GimmickGraphEditModel( const GimmickNodeRegistry& registry )
        : _pRegistry{ &registry }
        , _listNode{}
        , _listWire{}
        , _listOrphanWire{}
        , _listComment{}
        , _nextNodeGraphID{ 1 }
        , _nextWireGraphID{ 1 }
    {
    }

    void GimmickGraphEditModel::clear()
    {
        _listNode.clear();
        _listWire.clear();
        _listOrphanWire.clear();
        _listComment.clear();
        _nextNodeGraphID = 1;
        _nextWireGraphID = 1;
    }

    void GimmickGraphEditModel::populate( const vector<GimmickNodeDesc>& listNode, const vector<GameObjectHandle>& listTarget, const vector<GimmickWireDesc>& listWire,
                                          const vector<GraphCommentBox>& listComment )
    {
        clear();
        _listComment                                 = listComment;
        bool                                 bPlaced = false;
        unordered_map<hashed_string, uint32> mapIndexByID; // 겹친 id 는 첫 노드다(`findNodeIndexByID` 와 같다)
        for ( size_t index = 0; index < listNode.size(); ++index )
        {
            GimmickGraphNode node;
            node._id       = listNode[index]._id;
            node._type     = listNode[index]._type;
            node._params   = listNode[index]._params;
            node._target   = index < listTarget.size() ? listTarget[index] : GameObjectHandle{};
            node._position = listNode[index]._editorPosition;
            node._graphID  = _nextNodeGraphID++;
            bPlaced        = bPlaced || node._position._x != 0.0f || node._position._y != 0.0f;
            mapIndexByID.emplace( node._id, static_cast<uint32>( index ) );
            _listNode.push_back( std::move( node ) );
        }
        for ( const GimmickWireDesc& desc : listWire )
        {
            hashed_string fromNode;
            hashed_string fromPort;
            hashed_string toNode;
            hashed_string toPort;
            const bool    bParsed  = GimmickDef::splitPortReference( desc._from, fromNode, fromPort ) && GimmickDef::splitPortReference( desc._to, toNode, toPort );
            const auto    fromIter = bParsed ? mapIndexByID.find( fromNode ) : mapIndexByID.end();
            const auto    toIter   = bParsed ? mapIndexByID.find( toNode ) : mapIndexByID.end();
            if ( fromIter == mapIndexByID.end() || toIter == mapIndexByID.end() )
            {
                _listOrphanWire.push_back( desc ); // 끝을 못 찾은 배선은 버리지 않고 고아로 들고 있다가 그대로 내보낸다
                continue;
            }
            GimmickGraphWire wire;
            wire._fromNode = _listNode[fromIter->second]._graphID;
            wire._fromPort = fromPort.c_str();
            wire._toNode   = _listNode[toIter->second]._graphID;
            wire._toPort   = toPort.c_str();
            wire._bInvert  = desc._bInvert;
            wire._graphID  = _nextWireGraphID++;
            _listWire.push_back( std::move( wire ) );
        }
        if ( bPlaced == false )
            autoLayout();
    }

    void GimmickGraphEditModel::findWireEnds( const GimmickGraphWire& wire, uint32& outFromIndex, uint32& outToIndex ) const
    {
        outFromIndex = findNodeIndex( wire._fromNode ).value();
        outToIndex   = findNodeIndex( wire._toNode ).value();
    }

    string GimmickGraphEditModel::makePortReference( const GimmickGraphNode& node, string_view port ) const
    {
        StringBuilder<constant::buffer::kMax128> text;
        text.appendFormat( "%#.%#", node._id.c_str(), port );
        return text.toString();
    }

    void GimmickGraphEditModel::exportTo( vector<GimmickNodeDesc>& outListNode, vector<GameObjectHandle>& outListTarget, vector<GimmickWireDesc>& outListWire,
                                          vector<GraphCommentBox>& outListComment ) const
    {
        outListComment = _listComment;
        outListNode.clear();
        outListTarget.clear();
        outListWire.clear();
        for ( const GimmickGraphNode& node : _listNode )
        {
            GimmickNodeDesc desc;
            desc._id             = node._id;
            desc._type           = node._type;
            desc._params         = node._params;
            desc._editorPosition = node._position;
            outListNode.push_back( std::move( desc ) );
            outListTarget.push_back( node._target );
        }
        for ( const GimmickGraphWire& wire : _listWire )
        {
            uint32 fromIndex = 0;
            uint32 toIndex   = 0;
            findWireEnds( wire, fromIndex, toIndex );
            GimmickWireDesc desc;
            desc._from    = makePortReference( _listNode[fromIndex], wire._fromPort );
            desc._to      = makePortReference( _listNode[toIndex], wire._toPort );
            desc._bInvert = wire._bInvert;
            outListWire.push_back( std::move( desc ) );
        }
        for ( const GimmickWireDesc& orphan : _listOrphanWire )
        {
            outListWire.push_back( orphan );
        }
    }

    uint64 GimmickGraphEditModel::computeSignature() const
    {
        vector<GimmickNodeDesc>  listNode;
        vector<GameObjectHandle> listTarget;
        vector<GimmickWireDesc>  listWire;
        vector<GraphCommentBox>  listComment;
        exportTo( listNode, listTarget, listWire, listComment );
        // 항목은 리플렉션 직렬화로 글이 된다 — PROPERTY 를 더하면 서명이 저절로 따라간다(손으로 늘어놓은 칸은 빠뜨리면 되돌리기를 놓친다).
        StringBuilder<constant::buffer::kMax1024> text;
        for ( size_t index = 0; index < listNode.size(); ++index )
        {
            text.append( string_view{ XMLSerializer::serialize( &listNode[index], *GimmickNodeDesc::StaticType() ) } ).append( listTarget[index].objectID() );
        }
        for ( const GimmickWireDesc& wire : listWire )
        {
            text.append( string_view{ XMLSerializer::serialize( &wire, *GimmickWireDesc::StaticType() ) } );
        }
        for ( const GraphCommentBox& comment : listComment )
        {
            text.append( string_view{ XMLSerializer::serialize( &comment, *GraphCommentBox::StaticType() ) } );
        }
        return Hash::compute( text.c_str(), text.size(), TextCase::Exact );
    }

    optional<uint32> GimmickGraphEditModel::findNodeIndex( uint32 graphID ) const
    {
        return GimmickGraphEditModelInternal::findByGraphID( _listNode, graphID );
    }

    optional<uint32> GimmickGraphEditModel::findNodeIndexByID( const hashed_string& id ) const
    {
        return VectorUtil::findIndexBy<&GimmickGraphNode::_id, uint32>( _listNode, id );
    }

    optional<uint32> GimmickGraphEditModel::findWireIndex( uint32 wireGraphID ) const
    {
        return GimmickGraphEditModelInternal::findByGraphID( _listWire, wireGraphID );
    }

    const GimmickNodeType* GimmickGraphEditModel::findType( const GimmickGraphNode& node ) const
    {
        return _pRegistry->findType( node._type );
    }

    const GimmickNodeType* GimmickGraphEditModel::findTypeByGraphID( uint32 graphID ) const
    {
        const optional<uint32> index = findNodeIndex( graphID );
        return index.has_value() ? findType( _listNode[*index] ) : nullptr;
    }

    unordered_set<hashed_string> GimmickGraphEditModel::collectNodeIDs() const
    {
        unordered_set<hashed_string> uniqueID;
        for ( const GimmickGraphNode& node : _listNode )
        {
            uniqueID.insert( node._id );
        }
        return uniqueID;
    }

    hashed_string GimmickGraphEditModel::makeUniqueID( const hashed_string& type, const unordered_set<hashed_string>& uniqueUsed ) const
    {
        string base = type.c_str();
        if ( base.empty() == false )
            base[0] = static_cast<utf8>( CharUtil::toLower( base[0] ) );
        for ( int32 serial = 1;; ++serial )
        {
            StringBuilder<constant::buffer::kMax128> candidate;
            candidate.appendFormat( "%#_%#", base, serial );
            const hashed_string id( candidate.view() );
            if ( ContainerUtil::contains( uniqueUsed, id ) == false )
                return id;
        }
    }

    expected<uint32> GimmickGraphEditModel::addNode( const hashed_string& type )
    {
        if ( _pRegistry->findType( type ) == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "unknown gimmick node type", type.c_str() } );
        GimmickGraphNode node;
        node._id      = makeUniqueID( type, collectNodeIDs() );
        node._type    = type;
        node._graphID = _nextNodeGraphID++;
        _listNode.push_back( std::move( node ) );
        return _listNode.back()._graphID;
    }

    vector<uint32> GimmickGraphEditModel::duplicateNodes( const vector<uint32>& listGraphID, const float2& offset )
    {
        vector<uint32>                listNew;
        unordered_map<uint32, uint32> mapCopy; // 원본 번호 → 첫 사본 번호
        unordered_set<hashed_string>  uniqueID = collectNodeIDs();
        for ( const uint32 graphID : listGraphID )
        {
            const optional<uint32> index = findNodeIndex( graphID );
            if ( index.has_value() == false )
                continue; // 고른 뒤 지운 노드
            GimmickGraphNode copy = _listNode[*index];
            if ( findType( copy ) == nullptr )
                continue; // 모르는 종류는 `addNode` 처럼 만들지 않는다
            copy._id = makeUniqueID( copy._type, uniqueID );
            uniqueID.insert( copy._id );
            copy._graphID  = _nextNodeGraphID++;
            copy._position = copy._position + offset;
            copy._bPlaced  = false;
            mapCopy.emplace( graphID, copy._graphID );
            listNew.push_back( copy._graphID );
            _listNode.push_back( std::move( copy ) );
        }
        // 사본 끝은 새 번호라 있던 배선과 겹치지 않는다 — `addWire` 의 배선마다 전체 대조 없이 옮긴다.
        const size_t wireCount = _listWire.size();
        for ( size_t wireIndex = 0; wireIndex < wireCount; ++wireIndex )
        {
            const auto fromIter = mapCopy.find( _listWire[wireIndex]._fromNode );
            const auto toIter   = mapCopy.find( _listWire[wireIndex]._toNode );
            if ( fromIter == mapCopy.end() || toIter == mapCopy.end() )
                continue;
            GimmickGraphWire copy = _listWire[wireIndex];
            copy._fromNode        = fromIter->second;
            copy._toNode          = toIter->second;
            copy._graphID         = _nextWireGraphID++;
            _listWire.push_back( std::move( copy ) );
        }
        return listNew;
    }

    bool GimmickGraphEditModel::removeNode( uint32 graphID )
    {
        const optional<uint32> index = findNodeIndex( graphID );
        if ( index.has_value() == false )
            return false;
        VectorUtil::removeAt( _listNode, *index );
        VectorUtil::removeIf( _listWire, [graphID]( const GimmickGraphWire& wire )
        { return wire._fromNode == graphID || wire._toNode == graphID; } );
        return true;
    }

    expected<void> GimmickGraphEditModel::renameNode( uint32 graphID, const hashed_string& newID )
    {
        const optional<uint32> index = findNodeIndex( graphID );
        if ( index.has_value() == false )
            return unexpected( Error{ ErrorType::NotFound, "No such node" } );
        if ( newID.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "Node id is empty" } );
        const optional<uint32> other = findNodeIndexByID( newID );
        if ( other.has_value() && *other != *index )
            return unexpected( Error{ ErrorType::AlreadyExists, "Node id is already used by another node", newID.view() } );
        _listNode[*index]._id = newID;
        return {};
    }

    bool GimmickGraphEditModel::setNodeParam( uint32 graphID, string_view name, string_view value )
    {
        const optional<uint32> index = findNodeIndex( graphID );
        if ( index.has_value() == false || name.empty() )
            return false;
        GimmickGraphNode& node = _listNode[*index];
        vector<string>    listName;
        vector<string>    listValue;
        GimmickGraphEditModelInternal::parseParams( node._params, listName, listValue );
        const optional<size_t> found      = GimmickGraphEditModelInternal::findParamIndex( listName, name );
        const GimmickNodeType* pType      = findType( node );
        const optional<uint32> paramIndex = pType != nullptr ? pType->findParam( hashed_string( name ) ) : nullopt;
        const bool             bAsset     = paramIndex.has_value() && pType->_listParam[*paramIndex]._type == GimmickParamType::Asset;
        const string           written    = bAsset ? AssetIndex::makeIndexedReferenceText( value ) : string( value );
        if ( value.empty() )
        {
            if ( found.has_value() == false )
                return true;
            VectorUtil::removeAt( listName, *found );
            VectorUtil::removeAt( listValue, *found );
        }
        else if ( found.has_value() )
        {
            listValue[*found] = written;
        }
        else
        {
            listName.push_back( string( name ) );
            listValue.push_back( written );
        }
        node._params = GimmickGraphEditModelInternal::formatParams( listName, listValue );
        return true;
    }

    bool GimmickGraphEditModel::setNodeTarget( uint32 graphID, GameObjectHandle target )
    {
        const optional<uint32> index = findNodeIndex( graphID );
        if ( index.has_value() == false )
            return false;
        _listNode[*index]._target = target;
        return true;
    }

    expected<uint32> GimmickGraphEditModel::addWire( uint32 fromNode, string_view fromPort, uint32 toNode, string_view toPort )
    {
        const optional<uint32> foundFrom = findNodeIndex( fromNode );
        const optional<uint32> foundTo   = findNodeIndex( toNode );
        if ( foundFrom.has_value() == false || foundTo.has_value() == false )
            return unexpected( Error{ ErrorType::NotFound, "No such node" } );
        const uint32           fromIndex = *foundFrom;
        const uint32           toIndex   = *foundTo;
        const GimmickNodeType* pFromType = findType( _listNode[fromIndex] );
        const GimmickNodeType* pToType   = findType( _listNode[toIndex] );
        if ( pFromType == nullptr || pToType == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "The node type is unknown" } );
        if ( pFromType->findOutput( hashed_string( fromPort ) ).has_value() == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "The first end is not an output port of its node", fromPort } );
        if ( pToType->findInput( hashed_string( toPort ) ).has_value() == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "The second end is not an input port of its node", toPort } );
        for ( const GimmickGraphWire& wire : _listWire )
        {
            const bool bWireExists = wire._fromNode == fromNode && wire._toNode == toNode && StringUtil::equals( wire._fromPort, fromPort, TextCase::IgnoreCase ) &&
                                     StringUtil::equals( wire._toPort, toPort, TextCase::IgnoreCase );
            if ( bWireExists )
                return unexpected( Error{ ErrorType::AlreadyExists, "The wire already exists" } );
        }
        GimmickGraphWire wire;
        wire._fromNode       = fromNode;
        wire._fromPort       = string( fromPort );
        wire._toNode         = toNode;
        wire._toPort         = string( toPort );
        wire._graphID        = _nextWireGraphID++;
        const uint32 graphID = wire._graphID;
        _listWire.push_back( std::move( wire ) );
        return graphID;
    }

    bool GimmickGraphEditModel::removeWire( uint32 wireGraphID )
    {
        const optional<uint32> index = findWireIndex( wireGraphID );
        if ( index.has_value() == false )
            return false;
        VectorUtil::removeAt( _listWire, *index );
        return true;
    }

    bool GimmickGraphEditModel::setWireInvert( uint32 wireGraphID, bool bInvert )
    {
        const optional<uint32> index = findWireIndex( wireGraphID );
        if ( index.has_value() == false )
            return false;
        _listWire[*index]._bInvert = bInvert;
        return true;
    }

    int32 GimmickGraphEditModel::removeOrphanWires()
    {
        const int32 count = static_cast<int32>( _listOrphanWire.size() );
        _listOrphanWire.clear();
        return count;
    }

    void GimmickGraphEditModel::autoLayout()
    {
        const size_t  nodeCount = _listNode.size();
        vector<int32> listLevel( nodeCount, 0 );
        // 배선 끝의 자리는 패스마다 다시 찾지 않고 한 번만 찾는다(패스 수 × 배선 수 × 선형 탐색을 피한다)
        vector<uint32> listFromIndex( _listWire.size(), 0 );
        vector<uint32> listToIndex( _listWire.size(), 0 );
        for ( size_t wireIndex = 0; wireIndex < _listWire.size(); ++wireIndex )
        {
            findWireEnds( _listWire[wireIndex], listFromIndex[wireIndex], listToIndex[wireIndex] );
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
            GimmickGraphNode& node = _listNode[index];
            node._position         = float2{ static_cast<float32>( level ) * GimmickGraphEditModelInternal::kColumnWidth,
                                             static_cast<float32>( listRowOfLevel[level] ) * GimmickGraphEditModelInternal::kRowHeight };
            node._bPlaced          = false;
            ++listRowOfLevel[level];
        }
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

    void GimmickGraphEditModel::exportDef( GimmickDef& outDef, ValidationContext& context ) const
    {
        outDef.clear();
        outDef.setSourceName( "GimmickGraph" );
        vector<string_view> listBadPair;
        for ( const GimmickGraphNode& node : _listNode )
        {
            listBadPair.clear();
            outDef.addNode( node._id, node._type ).applyParamsText( node._params, listBadPair );
            for ( const string_view pair : listBadPair )
            {
                StringBuilder<constant::buffer::kMax256> message;
                message.appendFormat( "node '%#' has a parameter without name=value: '%#'", node._id.c_str(), pair );
                GimmickGraphEditModelInternal::addIssue( context, node._graphID, message.view() );
            }
        }
        for ( const GimmickGraphWire& wire : _listWire )
        {
            uint32 fromIndex = 0;
            uint32 toIndex   = 0;
            findWireEnds( wire, fromIndex, toIndex );
            (void)outDef.addWire( makePortReference( _listNode[fromIndex], wire._fromPort ), makePortReference( _listNode[toIndex], wire._toPort ),
                                  wire._bInvert ); // 둘 다 "node.port" 모양이라 실패하지 않는다
        }
    }

    void GimmickGraphEditModel::validate( ValidationContext& context ) const
    {
        GimmickDef def;
        exportDef( def, context );
        ValidationContext circuitIssues;
        (void)Gimmick::validate( def, *_pRegistry, circuitIssues );
        NameHashCollisionMap<uint32, uint32> mapNodeHashToGraphID; // 노드 id 해시 → 그래프 번호
        // 뒤에서부터 넣어 겹친 id 는 첫 노드가 남는다. 해시 충돌은 `Gimmick::validate` 가 이미 문제로 적었다.
        for ( size_t index = _listNode.size(); index > 0; --index )
        {
            const GimmickGraphNode& node = _listNode[index - 1];
            (void)mapNodeHashToGraphID.assign( node._id.view(), node._id.getHash(), node._graphID );
        }
        for ( const ValidationIssue& issue : circuitIssues.getIssues() )
        {
            // 회로 검증은 노드 id 의 해시를 출처로 적는다(0 은 회로 전체) — 그래프 번호로 바꾼다.
            const uint32* pGraphID = issue._sourceID != 0 ? mapNodeHashToGraphID.find( static_cast<uint32>( issue._sourceID ) ) : nullptr;
            GimmickGraphEditModelInternal::addIssue( context, pGraphID != nullptr ? *pGraphID : kNoGraphID, issue._message );
        }
        for ( const GimmickWireDesc& orphan : _listOrphanWire )
        {
            StringBuilder<constant::buffer::kMax256> message;
            message.appendFormat( "wire '%#' -> '%#' points at a node that does not exist", orphan._from, orphan._to );
            GimmickGraphEditModelInternal::addIssue( context, kNoGraphID, message.view() );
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

    float2 GimmickGraphEditModel::computeNewNodePosition() const
    {
        using Internal  = GimmickGraphEditModelInternal;
        float32 lowestY = -Internal::kRowHeight;
        for ( const GimmickGraphNode& node : _listNode )
        {
            lowestY = node._position._y > lowestY ? node._position._y : lowestY;
        }
        return float2{ 0.0f, lowestY + Internal::kRowHeight };
    }
} // namespace sw::editor
