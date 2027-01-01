#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Graph/DependencyGraph.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/Name/NameHashCollisionMap.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct GimmickInternal
        {
            /// @brief 상태 바이트의 노드 하나 최소 크기입니다. id · 종류 · 출력 · 지난 입력 · 트리거 값 · 충격(4 바이트씩) + 상태 판(2) + 슬롯 수 둘(4 바이트씩)
            static constexpr uint32 kNodeStateMinBytes = 34;
            /// @brief 상태 슬롯 하나(float32 · int32)의 바이트입니다.
            static constexpr uint32 kSlotBytes = 4;

            /** @brief 이름들을 `, ` 로 이어 @p outText 에 덧붙입니다. 없으면 `none` 입니다. */
            static void appendNames( StringBuilder<constant::buffer::kMax512>& outText, const vector<hashed_string>& listName )
            {
                if ( listName.empty() )
                {
                    outText.append( "none" );
                    return;
                }
                StringUtil::appendJoined( outText, listName, ", ", []( const hashed_string& name )
                { return name.c_str(); } );
            }

            /** @brief 매개변수 문자열을 종류의 형식대로 해석합니다. 읽지 못하면 까닭(오류 글에 넣는다)이고, 읽었으면 nullptr 입니다. */
            [[nodiscard]] static const utf8* parseParam( const GimmickParamInfo& paramInfo, const string& text, GimmickParamValue& outValue )
            {
                if ( paramInfo._type == GimmickParamType::Asset )
                {
                    const expected<AssetReferenceTarget> target = AssetRefBase::readTarget( text, *paramInfo._pAssetType );
                    if ( target.has_value() == false )
                    {
                        if ( target.error().type() == Error::Type::Unsupported )
                            return "not an asset of the type the parameter takes";
                        return target.error().type() == Error::Type::InvalidArgument ? "not a valid asset reference (guid:<32 hex digits>)" : "an asset that is not in the asset index";
                    }
                    outValue._asset = AssetID{ target->_path };
                    return nullptr;
                }
                outValue._text = text;
                if ( paramInfo._type == GimmickParamType::Text )
                    return nullptr;
                if ( paramInfo._type == GimmickParamType::Flag )
                {
                    // 빈 글은 빈 플래그로 두고 종류의 초기화가 거절한다(`flag needs a game flag name`).
                    const optional<FlagName> flag = text.empty() ? optional<FlagName>{ FlagName{} } : FlagRegistry::find( text );
                    if ( flag.has_value() == false )
                        return "not a flag declared in the flag tables (*.flags.xml)";
                    outValue._flag = *flag;
                    return nullptr;
                }
                vector<float32> listValue;
                const bool      bParsed    = XMLReadUtil::parseFloatList( text, 4, listValue );
                const bool      bNotSingle = paramInfo._type == GimmickParamType::Number && listValue.size() != 1;
                if ( bParsed == false || bNotSingle )
                    return "not a number";
                listValue.resize( 4, 0.0f ); // 벡터는 모자란 성분이 0 이다
                outValue._vector = float4{ listValue[0], listValue[1], listValue[2], listValue[3] };
                return nullptr;
            }

            /** @brief 문제를 적습니다. 출처 id 는 @p nodeID 의 해시이고 비면 0(회로 전체)이다 — 편집 모델이 이것으로 그래프 노드를 찾는다. */
            static void addError( ValidationContext& context, const hashed_string& nodeID, const string_view message )
            {
                context.setSource( nodeID.empty() ? 0 : static_cast<uint64>( nodeID.getHash() ), context.getSourceLabel() );
                context.addError( message );
            }
        };
    } // namespace

    Gimmick::Gimmick()
        : _listNode{}
        , _listInputWire{}
        , _listParam{}
        , _listFloatState{}
        , _listIntState{}
        , _listOrder{}
        , _initialState{}
        , _timestep{}
        , _stepIndex{ 0 }
        , _stepTime{ constant::time::kDefaultFixedStepSeconds }
        , _listTransition{}
    {
    }

    void Gimmick::clear()
    {
        _listNode.clear();
        _listInputWire.clear();
        _listParam.clear();
        _listFloatState.clear();
        _listIntState.clear();
        _listOrder.clear();
        _initialState = GimmickState{};
        _timestep.reset();
        _stepIndex = 0;
        _listTransition.clear();
    }

    bool Gimmick::validate( const GimmickDef& def, const GimmickNodeRegistry& registry, ValidationContext& context )
    {
        Gimmick circuit;
        return circuit.populate( def, registry, context );
    }

    bool Gimmick::populate( const GimmickDef& def, const GimmickNodeRegistry& registry, ValidationContext& context )
    {
        const size_t issueBase = context.getIssues().size();
        clear();
        _stepTime = def.getStepTime() > 0.0f ? def.getStepTime() : constant::time::kDefaultFixedStepSeconds;
        _timestep = FixedTimestep( _stepTime, constant::time::kDefaultMaxFrameSeconds );

        // 상태가 담을 수 있는 노드 수를 넘으면 다른 검증 전에 멈춘다(노드마다 할당하지 않는다).
        const vector<GimmickDef::NodeDef>& listNodeDef = def.getNodes();
        if ( listNodeDef.size() > GimmickState::kMaxNodeCount )
        {
            utf8 arrBuffer[constant::buffer::kMax256]{};
            formatstring( arrBuffer, constant::buffer::kMax256, "%#: %# nodes, more than the %# a circuit state holds", def.describeSource().c_str(),
                          static_cast<uint64>( listNodeDef.size() ), GimmickState::kMaxNodeCount );
            GimmickInternal::addError( context, hashed_string{}, arrBuffer );
            return false;
        }
        populateNodes( def, registry, context );
        populateWires( def, context );
        initializeNodeStates( def, context );
        computeEvaluationOrder( def, context );
        context.setSource( 0, context.getSourceLabel() ); // 부르는 쪽이 이어 적는 결과에 마지막 노드가 남지 않게
        if ( context.getIssues().size() != issueBase )
        {
            clear();
            return false;
        }
        saveState( _initialState );
        return true;
    }

    void Gimmick::populateNodes( const GimmickDef& def, const GimmickNodeRegistry& registry, ValidationContext& context )
    {
        using Internal                                 = GimmickInternal;
        const vector<GimmickDef::NodeDef>& listNodeDef = def.getNodes();
        _listNode.resize( listNodeDef.size() );
        // 저장 상태는 노드를 id 의 32 비트 해시로 짝짓는다(`loadState`) — 같은 해시의 두 id 를 공용 충돌 검사 map 으로 막는다.
        NameHashCollisionMap<uint32> mapNodeID;
        unordered_set<hashed_string> uniqueID;
        for ( size_t nodeIndex = 0; nodeIndex < listNodeDef.size(); ++nodeIndex )
        {
            const GimmickDef::NodeDef& nodeDef = listNodeDef[nodeIndex];
            NodeInstance&              node    = _listNode[nodeIndex];
            node._id                           = nodeDef._id;
            if ( nodeDef._id.empty() )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: node #%# has no id", def.describeSource(), static_cast<uint64>( nodeIndex ) );
                Internal::addError( context, nodeDef._id, message.view() );
                continue;
            }
            if ( uniqueID.insert( nodeDef._id ).second == false )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: duplicate node id", def.describeNode( nodeDef ) );
                Internal::addError( context, nodeDef._id, message.view() );
            }
            const expected<void> assigned = mapNodeID.assign( nodeDef._id.view(), nodeDef._id.getHash() );
            if ( assigned.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: node ids share a 32-bit name hash (%#) - saved states match nodes by it; rename one", def.describeNode( nodeDef ), assigned.error().detail() );
                Internal::addError( context, nodeDef._id, message.view() );
            }
            node._pType = registry.findType( nodeDef._type );
            if ( node._pType == nullptr )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: unknown node type", def.describeNode( nodeDef ) );
                Internal::addError( context, nodeDef._id, message.view() );
                continue;
            }
            const GimmickNodeType& type = *node._pType;
            for ( const GimmickParamDef& param : nodeDef._listParam )
            {
                if ( type.findParam( param._name ).has_value() == false )
                {
                    vector<hashed_string> listParamName;
                    for ( const GimmickParamInfo& paramInfo : type._listParam )
                    {
                        listParamName.push_back( paramInfo._name );
                    }
                    StringBuilder<constant::buffer::kMax512> message;
                    message.appendFormat( "%#: unknown parameter '%#' (parameters: ", def.describeNode( nodeDef ), param._name.c_str() );
                    Internal::appendNames( message, listParamName );
                    message.append( ')' );
                    Internal::addError( context, nodeDef._id, message.view() );
                }
            }
            node._paramStart = static_cast<uint32>( _listParam.size() );
            for ( const GimmickParamInfo& paramInfo : type._listParam )
            {
                const string*     pText = nodeDef.findParam( paramInfo._name );
                GimmickParamValue value;
                const string&     text    = pText != nullptr ? *pText : paramInfo._defaultText;
                const utf8*       pReason = Internal::parseParam( paramInfo, text, value );
                if ( pReason != nullptr )
                {
                    StringBuilder<constant::buffer::kMax512> message;
                    message.appendFormat( "%#: parameter '%#' is %#: '%#'", def.describeNode( nodeDef ), paramInfo._name.c_str(), pReason, text );
                    Internal::addError( context, nodeDef._id, message.view() );
                }
                _listParam.push_back( value );
            }
            node._floatStart = static_cast<uint32>( _listFloatState.size() );
            node._intStart   = static_cast<uint32>( _listIntState.size() );
            _listFloatState.resize( _listFloatState.size() + type._floatStateCount, 0.0f );
            _listIntState.resize( _listIntState.size() + type._intStateCount, 0 );
        }
    }

    void Gimmick::populateWires( const GimmickDef& def, ValidationContext& context )
    {
        using Internal = GimmickInternal;
        vector<vector<InputWire>>           listWirePerNode( _listNode.size() );
        unordered_map<hashed_string, int32> mapNodeIndex; // 겹친 id 는 첫 노드다(`findNode` 와 같다)
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            mapNodeIndex.emplace( _listNode[nodeIndex]._id, static_cast<int32>( nodeIndex ) );
        }
        const auto findIndexed = [&mapNodeIndex]( const hashed_string& id ) -> optional<int32>
        {
            const auto iter = mapNodeIndex.find( id );
            return iter != mapNodeIndex.end() ? optional<int32>( iter->second ) : nullopt;
        };
        for ( const GimmickDef::WireDef& wire : def.getWires() )
        {
            StringBuilder<constant::buffer::kMax512> where;
            where.appendFormat( "%#: wire %#.%# -> %#.%#", def.describeSource(), wire._fromNode.c_str(), wire._fromPort.c_str(), wire._toNode.c_str(), wire._toPort.c_str() );
            const optional<int32> fromNode = findIndexed( wire._fromNode );
            const optional<int32> toNode   = findIndexed( wire._toNode );
            if ( fromNode.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: unknown source node '%#'", where.view(), wire._fromNode.c_str() );
                Internal::addError( context, wire._toNode, message.view() );
            }
            if ( toNode.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: unknown target node '%#'", where.view(), wire._toNode.c_str() );
                Internal::addError( context, wire._fromNode, message.view() );
            }
            const GimmickNodeType* pFromType = fromNode.has_value() ? _listNode[static_cast<size_t>( *fromNode )]._pType : nullptr;
            const GimmickNodeType* pToType   = toNode.has_value() ? _listNode[static_cast<size_t>( *toNode )]._pType : nullptr;
            const optional<uint32> fromPort  = pFromType != nullptr ? pFromType->findOutput( wire._fromPort ) : nullopt;
            const optional<uint32> toPort    = pToType != nullptr ? pToType->findInput( wire._toPort ) : nullopt;
            if ( pFromType != nullptr && fromPort.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: unknown output '%#' (outputs: ", where.view(), wire._fromPort.c_str() );
                Internal::appendNames( message, pFromType->_listOutput );
                message.append( ')' );
                Internal::addError( context, wire._fromNode, message.view() );
            }
            if ( pToType != nullptr && toPort.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: unknown input '%#' (inputs: ", where.view(), wire._toPort.c_str() );
                Internal::appendNames( message, pToType->_listInput );
                message.append( ')' );
                Internal::addError( context, wire._toNode, message.view() );
            }
            if ( fromPort.has_value() == false || toPort.has_value() == false )
                continue;
            InputWire input;
            input._sourceNode = static_cast<uint32>( *fromNode );
            input._sourcePort = static_cast<uint8>( *fromPort );
            input._targetPort = static_cast<uint8>( *toPort );
            input._bInvert    = wire._bInvert;
            listWirePerNode[static_cast<size_t>( *toNode )].push_back( input );
            _listNode[static_cast<size_t>( *toNode )]._connectedInputBits |= 1u << *toPort;
        }
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            NodeInstance& node = _listNode[nodeIndex];
            node._wireStart    = static_cast<uint32>( _listInputWire.size() );
            node._wireCount    = static_cast<uint32>( listWirePerNode[nodeIndex].size() );
            _listInputWire.insert( _listInputWire.end(), listWirePerNode[nodeIndex].begin(), listWirePerNode[nodeIndex].end() );
        }
    }

    void Gimmick::initializeNodeStates( const GimmickDef& def, ValidationContext& context )
    {
        const vector<GimmickDef::NodeDef>& listNodeDef = def.getNodes();
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            NodeInstance& node = _listNode[nodeIndex];
            if ( node._pType == nullptr || node._pType->_pInitialize == nullptr )
                continue;
            string             error;
            GimmickNodeContext nodeContext = makeContext( node );
            nodeContext._pError            = &error;
            if ( node._pType->_pInitialize( nodeContext ) == false )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: %#", def.describeNode( listNodeDef[nodeIndex] ), error.empty() ? string_view( "invalid parameters" ) : string_view( error ) );
                GimmickInternal::addError( context, listNodeDef[nodeIndex]._id, message.view() );
            }
            node._outputBits = nodeContext._outputBits;
        }
    }

    void Gimmick::computeEvaluationOrder( const GimmickDef& def, ValidationContext& context )
    {
        // 고리를 끊는 노드(Delay)는 앞 스텝의 입력을 쓰므로 맨 앞에 두고 간선에서 뺀다. 나머지는 배선의 원천이 먼저인 위상 순서다(준비된 것은 데이터 차례).
        const auto isEvaluated = []( const NodeInstance& node )
        { return node._pType != nullptr && node._pType->canBreakCycle() == false; };
        DependencyGraph graph{ static_cast<uint32>( _listNode.size() ) };
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            const NodeInstance& node = _listNode[nodeIndex];
            if ( isEvaluated( node ) == false )
            {
                if ( node._pType != nullptr )
                    _listOrder.push_back( static_cast<uint32>( nodeIndex ) );
                continue;
            }
            for ( uint32 wireIndex = 0; wireIndex < node._wireCount; ++wireIndex )
            {
                const uint32 sourceIndex = _listInputWire[node._wireStart + wireIndex]._sourceNode;
                if ( isEvaluated( _listNode[sourceIndex] ) )
                    graph.addDependency( static_cast<uint32>( nodeIndex ), sourceIndex );
            }
        }
        const DependencyGraph::Order order = graph.sortInDataOrder();
        if ( order.isSorted() == false )
        {
            StringBuilder<constant::buffer::kMax512> message;
            message.appendFormat( "%#: signal loop without a Delay through nodes ", def.describeSource() );
            bool bFirstNode = true;
            for ( const uint32 nodeIndex : order._listCycle )
            {
                if ( bFirstNode == false )
                    message.append( " -> " );
                bFirstNode = false;
                message.append( _listNode[nodeIndex]._id.c_str() );
            }
            GimmickInternal::addError( context, hashed_string{}, message.view() ); // 고리는 여러 노드의 문제다
            return;
        }
        for ( const uint32 nodeIndex : order._listOrder )
        {
            if ( isEvaluated( _listNode[nodeIndex] ) )
                _listOrder.push_back( nodeIndex );
        }
    }

    GimmickNodeContext Gimmick::makeContext( NodeInstance& node )
    {
        GimmickNodeContext context;
        context._pParam             = _listParam.data() + node._paramStart;
        context._pFloatState        = _listFloatState.data() + node._floatStart;
        context._pIntState          = _listIntState.data() + node._intStart;
        context._triggerValue       = node._triggerValue;
        context._triggerImpulse     = node._triggerImpulse;
        context._pathLength         = node._pathLength;
        context._stepTime           = _stepTime;
        context._stepIndex          = _stepIndex;
        context._previousInputBits  = node._previousInputBits;
        context._connectedInputBits = node._connectedInputBits;
        context._outputBits         = node._outputBits;
        return context;
    }

    uint32 Gimmick::collectInputs( const NodeInstance& node ) const
    {
        uint32 bits = 0;
        for ( uint32 wireIndex = 0; wireIndex < node._wireCount; ++wireIndex )
        {
            const InputWire& wire    = _listInputWire[node._wireStart + wireIndex];
            const bool       bSource = ( _listNode[wire._sourceNode]._outputBits & ( 1u << wire._sourcePort ) ) != 0;
            if ( bSource != ( wire._bInvert == SW_TRUE ) )
                bits |= 1u << wire._targetPort;
        }
        return bits;
    }

    void Gimmick::step()
    {
        for ( const uint32 nodeIndex : _listOrder )
        {
            NodeInstance&      node     = _listNode[nodeIndex];
            const bool         bBreaker = node._pType->canBreakCycle();
            GimmickNodeContext context  = makeContext( node );
            context._inputBits          = bBreaker ? node._previousInputBits : collectInputs( node );
            node._pType->_pStep( context );
            if ( context._outputBits != node._outputBits )
            {
                // 진단 기록 — 고정 용량 고리(상태 · 해시에 들지 않는다).
                _listTransition.push( OutputTransition{ _stepIndex, static_cast<int32>( nodeIndex ), node._outputBits, context._outputBits } );
            }
            node._outputBits = context._outputBits;
            if ( bBreaker == false )
                node._previousInputBits = context._inputBits;
        }
        // 고리를 끊는 노드는 모든 노드가 이번 스텝을 실행한 뒤의 입력을 받아 둔다.
        for ( const uint32 nodeIndex : _listOrder )
        {
            NodeInstance& node = _listNode[nodeIndex];
            if ( node._pType->canBreakCycle() == false )
                continue;
            GimmickNodeContext context = makeContext( node );
            context._inputBits         = collectInputs( node );
            node._pType->_pCommit( context );
            node._previousInputBits = context._inputBits;
        }
        for ( NodeInstance& node : _listNode )
        {
            node._triggerImpulse = 0.0f;
        }
        ++_stepIndex;
    }

    void Gimmick::collectRecentTransitions( vector<OutputTransition>& outListTransition ) const
    {
        outListTransition.clear();
        for ( const OutputTransition& transition : _listTransition )
        {
            outListTransition.push_back( transition );
        }
    }

    int32 Gimmick::update( GameSeconds frameTime )
    {
        if ( isBuilt() == false )
            return 0;
        const int32 stepCount = _timestep.consume( frameTime ).getCount();
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            step();
        }
        return stepCount;
    }

    int32 Gimmick::consumeTime( GameSeconds frameTime )
    {
        return isBuilt() ? _timestep.consume( frameTime ).getCount() : 0;
    }

    void Gimmick::resetToInitial()
    {
        if ( isBuilt() )
            copyState( _initialState ); // 같은 회로가 만든 상태라 노드 순서가 같다
    }

    void Gimmick::setTriggerValue( int32 node, float32 value )
    {
        if ( 0 <= node && node < getNodeCount() )
            _listNode[static_cast<size_t>( node )]._triggerValue = value;
    }

    void Gimmick::addTriggerImpulse( int32 node, float32 amount )
    {
        if ( 0 <= node && node < getNodeCount() )
            _listNode[static_cast<size_t>( node )]._triggerImpulse += amount;
    }

    void Gimmick::appendRaisedOutputs( const vector<int32>& listPortByNode, vector<int32>& inoutListNode ) const
    {
        const int32 nodeCount = MathUtil::min( getNodeCount(), static_cast<int32>( listPortByNode.size() ) );
        for ( int32 node = 0; node < nodeCount; ++node )
        {
            if ( getOutput( node, listPortByNode[static_cast<size_t>( node )] ) )
                inoutListNode.push_back( node );
        }
    }

    optional<int32> Gimmick::resolveOutput( int32 node, const hashed_string& name ) const
    {
        const optional<uint32> portIndex = getType( node ).findOutput( name );
        if ( portIndex.has_value() == false )
            return nullopt;
        return static_cast<int32>( *portIndex );
    }

    void Gimmick::setPathLength( int32 node, float32 length )
    {
        if ( 0 <= node && node < getNodeCount() )
            _listNode[static_cast<size_t>( node )]._pathLength = length;
    }

    optional<int32> Gimmick::findNode( const hashed_string& id ) const
    {
        return VectorUtil::findIndexBy<&NodeInstance::_id, int32>( _listNode, id );
    }

    float32 Gimmick::getActuatorValue( int32 node ) const
    {
        const NodeInstance& runtime = _listNode[static_cast<size_t>( node )];
        return runtime._pType->_floatStateCount > 0 ? _listFloatState[runtime._floatStart] : 0.0f;
    }

    int32 Gimmick::getIntState( int32 node, int32 slot ) const
    {
        const NodeInstance& runtime = _listNode[static_cast<size_t>( node )];
        if ( slot < 0 || slot >= static_cast<int32>( runtime._pType->_intStateCount ) )
            return 0;
        return _listIntState[runtime._intStart + static_cast<uint32>( slot )];
    }

    optional<GimmickParamSlot> Gimmick::resolveParam( int32 node, const hashed_string& name ) const
    {
        const NodeInstance&    runtime    = _listNode[static_cast<size_t>( node )];
        const optional<uint32> paramIndex = runtime._pType->findParam( name );
        if ( paramIndex.has_value() == false )
            return nullopt;
        return GimmickParamSlot( runtime._paramStart + *paramIndex );
    }

    float32 Gimmick::getParamNumber( GimmickParamSlot slot ) const
    {
        SW_ASSERT( slot._index < _listParam.size() );
        return _listParam[slot._index]._vector._x;
    }

    float3 Gimmick::getParamVector( GimmickParamSlot slot ) const
    {
        SW_ASSERT( slot._index < _listParam.size() );
        const float4& value = _listParam[slot._index]._vector;
        return float3{ value._x, value._y, value._z };
    }

    const string& Gimmick::getParamText( GimmickParamSlot slot ) const
    {
        SW_ASSERT( slot._index < _listParam.size() );
        return _listParam[slot._index]._text;
    }

    const FlagName& Gimmick::getParamFlag( GimmickParamSlot slot ) const
    {
        SW_ASSERT( slot._index < _listParam.size() );
        return _listParam[slot._index]._flag;
    }

    const AssetID& Gimmick::getParamAsset( GimmickParamSlot slot ) const
    {
        SW_ASSERT( slot._index < _listParam.size() );
        return _listParam[slot._index]._asset;
    }

    void Gimmick::saveState( GimmickState& outState ) const
    {
        outState._stepIndex   = _stepIndex;
        outState._accumulator = _timestep.getAccumulator();
        outState._listNode.resize( _listNode.size() );
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            const NodeInstance&    node  = _listNode[nodeIndex];
            const GimmickNodeType& type  = *node._pType;
            GimmickNodeState&      state = outState._listNode[nodeIndex];
            state._id                    = node._id.getHash();
            state._type                  = type._name.getHash();
            state._outputBits            = node._outputBits;
            state._previousInputBits     = node._previousInputBits;
            state._triggerValue          = node._triggerValue;
            state._triggerImpulse        = node._triggerImpulse;
            state._stateVersion          = type._stateVersion;
            state._listFloatState.assign( _listFloatState.begin() + node._floatStart, _listFloatState.begin() + node._floatStart + type._floatStateCount );
            state._listIntState.assign( _listIntState.begin() + node._intStart, _listIntState.begin() + node._intStart + type._intStateCount );
        }
    }

    void Gimmick::writeNode( size_t nodeIndex, const GimmickNodeState& state )
    {
        NodeInstance& node      = _listNode[nodeIndex];
        node._outputBits        = state._outputBits;
        node._previousInputBits = state._previousInputBits;
        node._triggerValue      = state._triggerValue;
        node._triggerImpulse    = state._triggerImpulse;
        std::copy( state._listFloatState.begin(), state._listFloatState.end(), _listFloatState.begin() + node._floatStart );
        std::copy( state._listIntState.begin(), state._listIntState.end(), _listIntState.begin() + node._intStart );
    }

    void Gimmick::copyState( const GimmickState& state )
    {
        SW_ASSERT( state._listNode.size() == _listNode.size() );
        _stepIndex                                 = state._stepIndex;
        [[maybe_unused]] const bool bTimerRestored = _timestep.restoreAccumulator( state._accumulator );
        SW_ASSERT( bTimerRestored ); // 처음 상태 · 되감기 사본은 이 회로가 쓴 값이다
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            writeNode( nodeIndex, state._listNode[nodeIndex] );
        }
    }

    Gimmick::StateLoad Gimmick::loadState( const GimmickState& state, GimmickStateMatch weakestAccepted )
    {
        // 1) 짝짓기: 저장 노드마다 같은 id 의 회로 노드를 찾는다. 노드 순서가 그대로인 흔한 경우는 같은 번호를 먼저 본다.
        StateLoad                result;
        vector<optional<uint32>> listSavedIndex( _listNode.size() ); // 회로 노드마다 짝인 저장 노드 번호(짝이 없으면 비어 있다)
        uint32                   droppedCount = 0;
        for ( size_t savedIndex = 0; savedIndex < state._listNode.size(); ++savedIndex )
        {
            const GimmickNodeState& saved = state._listNode[savedIndex];
            optional<int32>         nodeIndex;
            const bool              bSameSlot = savedIndex < _listNode.size() && _listNode[savedIndex]._id.getHash() == saved._id;
            if ( bSameSlot )
            {
                nodeIndex = static_cast<int32>( savedIndex );
            }
            else
            {
                for ( size_t candidate = 0; candidate < _listNode.size(); ++candidate )
                {
                    if ( _listNode[candidate]._id.getHash() == saved._id )
                    {
                        nodeIndex = static_cast<int32>( candidate );
                        break;
                    }
                }
            }
            if ( nodeIndex.has_value() == false )
            {
                ++droppedCount; // 회로에서 지운 노드
                continue;
            }
            const size_t           node     = static_cast<size_t>( *nodeIndex );
            const GimmickNodeType& type     = *_listNode[node]._pType;
            const bool             bChanged = saved._type != type._name.getHash() || saved._stateVersion != type._stateVersion ||
                                              saved._listFloatState.size() != type._floatStateCount || saved._listIntState.size() != type._intStateCount;
            // 슬롯 수가 맞은 뒤에만 값을 본다. 범위 밖 값은 스텝 함수의 인덱스 · 시프트가 된다.
            const bool bOutOfRange = bChanged == false && type._pIsStateInRange != nullptr && type._pIsStateInRange( saved._listIntState.data() ) == false;
            if ( bChanged || bOutOfRange )
            {
                result._changedNode = nodeIndex;
                return result; // Mismatch
            }
            if ( listSavedIndex[node].has_value() )
                return result; // 같은 id 가 둘인 저장 상태 — Mismatch, 바뀐 노드 없음
            listSavedIndex[node] = static_cast<uint32>( savedIndex );
        }

        // 2) 맞는 정도와 받아들이는 한계
        bool bEveryNodeSaved = droppedCount == 0;
        for ( const optional<uint32> savedIndex : listSavedIndex )
        {
            bEveryNodeSaved = bEveryNodeSaved && savedIndex.has_value();
        }
        result._match = bEveryNodeSaved ? GimmickStateMatch::Exact : GimmickStateMatch::NodeSetChanged;
        if ( static_cast<uint8>( result._match ) > static_cast<uint8>( weakestAccepted ) )
            return result;

        // 3) 옮기기: 짝이 없는 회로 노드(새로 더한 노드)는 처음 상태다. 쌓인 시간을 타이머가 거절하면(음수 · NaN · 상한 넘음) 아무것도 옮기지 않는다.
        FixedTimestep timestep = _timestep;
        if ( timestep.restoreAccumulator( state._accumulator ) == false )
            return result;
        if ( result._match != GimmickStateMatch::Exact )
            copyState( _initialState );
        _stepIndex = state._stepIndex;
        _timestep  = timestep;
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            if ( listSavedIndex[nodeIndex].has_value() )
                writeNode( nodeIndex, state._listNode[*listSavedIndex[nodeIndex]] );
        }
        result._bApplied = true;
        return result;
    }

    void Gimmick::serializeState( StateIO& io )
    {
        GimmickState state;
        if ( io.isWriting() )
            saveState( state );
        io.value( state._stepIndex );
        io.value( state._accumulator );
        io.validate( 0.0f <= state._accumulator && state._accumulator <= _stepTime ); // NaN 은 비교가 거짓이라 여기서 걸린다
        io.list( state._listNode, GimmickInternal::kNodeStateMinBytes, [&io]( GimmickNodeState& node )
        {
            io.value( node._id );
            io.value( node._type );
            io.value( node._outputBits );
            io.value( node._previousInputBits );
            io.value( node._triggerValue );
            io.value( node._triggerImpulse );
            io.value( node._stateVersion );
            io.list( node._listFloatState, GimmickInternal::kSlotBytes, [&io]( float32& slot )
            { io.value( slot ); } );
            io.list( node._listIntState, GimmickInternal::kSlotBytes, [&io]( int32& slot )
            { io.value( slot ); } );
        } );
        if ( io.isReading() && io.isOk() )
            io.validate( loadState( state, GimmickStateMatch::NodeSetChanged )._bApplied );
    }

    uint64 Gimmick::computeStateHash() const
    {
        GimmickState state;
        saveState( state );
        BitWriter  writer;
        const bool bWritten = LayoutSerializer::write( state, writer );
        if ( bWritten == false )
        {
            // 개수는 populate 와 registerType 가 막았고 누적 시간은 음수가 될 수 없다. 남는 것은 실행의 결함이다.
            SW_LOG_ERROR_ID( "Gimmick.GimmickStateValue", "Logic circuit circuit state has a value outside its declared range at step %#", _stepIndex );
            SW_ASSERT( bWritten );
        }
        Hasher builder;
        builder.add( writer.getBytes().data(), static_cast<size_t>( writer.getByteCount() ) );
        return builder.finish();
    }

    bool GimmickFlagBinding::apply( const Gimmick& circuit, GameFlags& flags ) const
    {
        const bool bOn = circuit.getOutput( _node, 0 );
        if ( flags.hasFlag( _flag ) == bOn )
            return false;
        flags.setFlag( _flag, bOn ? 1 : 0 );
        return true;
    }

    optional<vector<GimmickFlagBinding>> GimmickFlagBinding::collect( const Gimmick& circuit, ValidationContext& context )
    {
        vector<GimmickFlagBinding> listBinding;
        bool                       bAllBound = true;
        for ( int32 node = 0; node < circuit.getNodeCount(); ++node )
        {
            const utf8* pFlagParam = circuit.getType( node )._scene._pWorldFlagParam;
            if ( pFlagParam == nullptr )
                continue;
            const optional<GimmickParamSlot> flag = circuit.resolveParam( node, hashed_string( pFlagParam ) );
            if ( flag.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax256> message;
                message.appendFormat( "Logic circuit node '%#': its type does not declare the world flag parameter '%#'", circuit.getNodeID( node ).c_str(), pFlagParam );
                GimmickInternal::addError( context, circuit.getNodeID( node ), message.view() );
                bAllBound = false;
                continue;
            }
            const FlagName worldFlag = circuit.getParamFlag( *flag ); // 선언 대조는 회로를 읽을 때 했다(`GimmickParamType::Flag`)
            if ( worldFlag.isValid() && FlagRegistry::findScope( worldFlag ) != FlagScope::World )
            {
                StringBuilder<constant::buffer::kMax256> message;
                message.appendFormat( "논리 회로 노드 '%#': 플래그 '%#' 의 범위가 World 가 아니다 - 회로의 출력은 누구의 것도 아니라 판의 플래그만 쓴다", circuit.getNodeID( node ).c_str(), worldFlag.getString() );
                GimmickInternal::addError( context, circuit.getNodeID( node ), message.view() );
                bAllBound = false;
                continue;
            }
            listBinding.push_back( GimmickFlagBinding{ node, worldFlag } );
        }
        if ( bAllBound == false )
        {
            context.setSource( 0, context.getSourceLabel() ); // 뒤에 적는 문제가 마지막 노드에 붙지 않게
            return nullopt;                                   // 끝까지 돈 것은 노드마다 오류를 남기려고다
        }
        return listBinding;
    }
} // namespace sw
