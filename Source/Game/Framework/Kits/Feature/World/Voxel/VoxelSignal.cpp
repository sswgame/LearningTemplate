#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelSignal.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct VoxelSignalInternal
        {
            static constexpr size_t      kGateInputs                  = 4;                          ///< `Or` 노드의 입력 A ~ D
            static constexpr const utf8* kGateInputArray[kGateInputs] = { ".A", ".B", ".C", ".D" }; ///< 배선 끝(`노드.입력`)의 입력 꼬리
            static constexpr int32       kNoNetwork                   = -1;                         ///< 전선이 아닌 칸
            static constexpr uint32      kCellBytes                   = sizeof( int32 ) * 3;

            static hashed_string makeID( const utf8* pPrefix, size_t index )
            {
                StringBuilder<constant::buffer::kMax64> name;
                name.append( pPrefix ).append( static_cast<uint32>( index ) );
                return hashed_string( name.c_str() );
            }

            static optional<size_t> findCell( const vector<VoxelCoord>& cells, const VoxelCoord& coord )
            {
                for ( size_t index = 0; index < cells.size(); ++index )
                {
                    if ( cells[index] == coord )
                        return index;
                }
                return nullopt;
            }

            /** @brief 좌표의 줄 세우기 순서입니다(x → y → z). */
            static bool isBefore( const VoxelCoord& left, const VoxelCoord& right )
            {
                if ( left._x != right._x )
                    return left._x < right._x;
                return left._y != right._y ? left._y < right._y : left._z < right._z;
            }

            /** @brief 좌표 순으로 줄 세운 칸 번호 @p orders 에서 @p coord 의 칸을 찾습니다(걸음 안의 이웃 찾기, 칸마다 목록을 훑지 않는다). */
            static optional<size_t> findOrderedCell( const vector<VoxelCoord>& cells, const vector<size_t>& orders, const VoxelCoord& coord )
            {
                const auto found = std::lower_bound( orders.begin(), orders.end(), coord, [&cells]( size_t index, const VoxelCoord& value )
                { return isBefore( cells[index], value ); } );
                if ( found == orders.end() || ( cells[*found] == coord ) == false )
                    return nullopt;
                return *found;
            }
        };
    } // namespace

    VoxelSignal::VoxelSignal()
        : _blocks{}
        , _cellList{}
        , _movableList{}
        , _stepBlocks{}
        , _stepInputs{}
        , _lastInputs{}
        , _stepOrders{}
        , _poweredCount{ 0 }
        , _bEvaluated{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void VoxelSignal::setBlocks( const VoxelBlockCatalog& catalog )
    {
        _blocks = VoxelSignalBlocks{};
        _movableList.assign( catalog.getBlocks().size() + 1, uint8{ 0 } ); // 번호는 공기(0) 다음부터다
        _bEvaluated = SW_FALSE;
        for ( const VoxelBlockDef& block : catalog.getBlocks() )
        {
            if ( block._index < _movableList.size() )
                _movableList[block._index] = block._bSolid && block._bBreakable ? uint8{ 1 } : uint8{ 0 };
            switch ( block._signal )
            {
                case VoxelSignalRole::LeverOff:
                    _blocks._leverOff = block._index;
                    break;
                case VoxelSignalRole::LeverOn:
                    _blocks._leverOn = block._index;
                    break;
                case VoxelSignalRole::Wire:
                    _blocks._wire = block._index;
                    break;
                case VoxelSignalRole::WireOn:
                    _blocks._wireOn = block._index;
                    break;
                case VoxelSignalRole::Piston:
                    _blocks._piston = block._index;
                    break;
                case VoxelSignalRole::PistonOn:
                    _blocks._pistonOn = block._index;
                    break;
                case VoxelSignalRole::Sensor:
                    _blocks._sensor = block._index;
                    break;
                case VoxelSignalRole::None:
                    break;
            }
        }
    }

    optional<VoxelBlockIndex> VoxelSignal::findToggled( const VoxelBlockCatalog& catalog, VoxelBlockIndex block )
    {
        const VoxelBlockDef* const pBlock = catalog.findBlock( block );
        if ( pBlock == nullptr )
            return nullopt;
        const bool bOff = pBlock->_signal == VoxelSignalRole::LeverOff;
        if ( bOff == false && pBlock->_signal != VoxelSignalRole::LeverOn )
            return nullopt;
        const VoxelSignalRole other = bOff ? VoxelSignalRole::LeverOn : VoxelSignalRole::LeverOff;
        for ( const VoxelBlockDef& candidate : catalog.getBlocks() )
        {
            if ( candidate._signal == other )
                return candidate._index;
        }
        return nullopt;
    }

    bool VoxelSignal::isSignalBlock( VoxelBlockIndex block ) const
    {
        if ( block == kVoxelAirBlock )
            return false;
        const bool bLever  = block == _blocks._leverOff || block == _blocks._leverOn;
        const bool bWire   = block == _blocks._wire || block == _blocks._wireOn;
        const bool bPiston = block == _blocks._piston || block == _blocks._pistonOn;
        return bLever || bWire || bPiston || block == _blocks._sensor;
    }

    void VoxelSignal::notifyEdit( const VoxelWorld& world, const VoxelCoord& coord )
    {
        const bool             bSignal = isSignalBlock( world.getBlock( coord ) );
        const optional<size_t> found   = VoxelSignalInternal::findCell( _cellList, coord );
        if ( bSignal && found.has_value() == false )
            _cellList.push_back( coord );
        else if ( bSignal == false && found.has_value() )
            _cellList.erase( _cellList.begin() + static_cast<ptrdiff_t>( *found ) );
    }

    void VoxelSignal::collectCells( const VoxelWorld& world )
    {
        clear();
        world.forEachStoredBlock( [this]( const VoxelCoord& coord, VoxelBlockIndex block )
        {
            if ( isSignalBlock( block ) )
                _cellList.push_back( coord );
        } );
        VectorUtil::sort( _cellList, &VoxelSignalInternal::isBefore ); // 저장본 사전의 차례가 상태 바이트에 들지 않게
    }

    void VoxelSignal::clear()
    {
        _cellList.clear();
        _poweredCount = 0;
        _bEvaluated   = SW_FALSE;
    }

    void VoxelSignal::collectStepInputs( const VoxelWorld& world, const VoxelCoord& feetCell )
    {
        _stepBlocks.clear();
        _stepInputs.clear();
        for ( const VoxelCoord& coord : _cellList )
        {
            const VoxelBlockIndex block = world.getBlock( coord );
            _stepBlocks.push_back( block );
            _stepInputs.push_back( coord._x );
            _stepInputs.push_back( coord._y );
            _stepInputs.push_back( coord._z );
            _stepInputs.push_back( static_cast<int32>( block ) );
            if ( block == kVoxelAirBlock )
                continue;
            if ( block == _blocks._sensor )
            {
                const bool bOccupied = coord == feetCell || coord + VoxelCoord{ 0, 1, 0 } == feetCell;
                _stepInputs.push_back( bOccupied ? 1 : 0 );
            }
            else if ( block == _blocks._piston || block == _blocks._pistonOn )
            {
                _stepInputs.push_back( static_cast<int32>( world.getBlock( coord + VoxelCoord{ 0, 1, 0 } ) ) );
                _stepInputs.push_back( static_cast<int32>( world.getBlock( coord + VoxelCoord{ 0, 2, 0 } ) ) );
            }
        }
    }

    void VoxelSignal::step( VoxelWorld& world, const VoxelCoord& feetCell, vector<VoxelCoord>& outMovedList )
    {
        outMovedList.clear();
        if ( _cellList.empty() )
        {
            _poweredCount = 0;
            return;
        }

        // 같은 입력이면 같은 결과다. 회로(노드 이름 · 배선 글 · 묶음 채우기)를 걸음마다 다시 만들지 않고, 켜진 수는 마지막 계산 값을 둔다.
        collectStepInputs( world, feetCell );
        const bool bSameInputs = _bEvaluated == SW_TRUE && _stepInputs.size() == _lastInputs.size() && std::equal( _stepInputs.begin(), _stepInputs.end(), _lastInputs.begin() );
        if ( bSameInputs )
            return;
        std::swap( _lastInputs, _stepInputs );
        _bEvaluated   = SW_TRUE;
        _poweredCount = 0;

        const size_t                   cellCount = _cellList.size();
        const vector<VoxelBlockIndex>& blocks    = _stepBlocks;
        vector<int32>                  networks( cellCount, VoxelSignalInternal::kNoNetwork );
        _stepOrders.resize( cellCount );
        for ( size_t index = 0; index < cellCount; ++index )
        {
            _stepOrders[index] = index;
        }
        VectorUtil::sort( _stepOrders, [this]( size_t left, size_t right )
        { return VoxelSignalInternal::isBefore( _cellList[left], _cellList[right] ); } );

        const auto isWire = [this]( VoxelBlockIndex block )
        { return block != kVoxelAirBlock && ( block == _blocks._wire || block == _blocks._wireOn ); };
        const auto isSource = [this]( VoxelBlockIndex block )
        { return block != kVoxelAirBlock && ( block == _blocks._leverOff || block == _blocks._leverOn || block == _blocks._sensor ); };
        const auto collectNeighbors = [this]( size_t index, vector<size_t>& outList )
        {
            outList.clear();
            for ( int32 face = 0; face < kVoxelFaceCount; ++face )
            {
                const optional<size_t> other = VoxelSignalInternal::findOrderedCell( _cellList, _stepOrders, _cellList[index] + VoxelCoord::getFaceOffset( static_cast<VoxelFace>( face ) ) );
                if ( other.has_value() )
                    outList.push_back( *other );
            }
        };

        // 전선 묶음마다 이어진 스위치 · 감지기를 모은다.
        vector<vector<size_t>> networkSources;
        vector<size_t>         neighbors;
        for ( size_t start = 0; start < cellCount; ++start )
        {
            if ( isWire( blocks[start] ) == false || networks[start] >= 0 )
                continue;
            const int32    network = static_cast<int32>( networkSources.size() );
            vector<size_t> openList{ start };
            networkSources.emplace_back();
            networks[start] = network;
            while ( openList.empty() == false )
            {
                const size_t current = openList.back();
                openList.pop_back();
                collectNeighbors( current, neighbors );
                for ( const size_t other : neighbors )
                {
                    if ( isSource( blocks[other] ) )
                    {
                        VectorUtil::addUnique( networkSources.back(), other );
                    }
                    else if ( isWire( blocks[other] ) && networks[other] < 0 )
                    {
                        networks[other] = network;
                        openList.push_back( other );
                    }
                }
            }
        }

        // 스위치 · 감지기는 Trigger, 묶음은 Or(입력이 넷을 넘으면 잇는다) 노드다.
        GimmickDef            def;
        vector<size_t>        sources;
        vector<hashed_string> networkOutputs( networkSources.size() );
        for ( size_t index = 0; index < cellCount; ++index )
        {
            if ( isSource( blocks[index] ) == false )
                continue;
            (void)def.addNode( VoxelSignalInternal::makeID( "s", index ), hashed_string( "Signal" ) );
            sources.push_back( index );
        }
        size_t gateCount = 0;
        for ( size_t network = 0; network < networkSources.size(); ++network )
        {
            const vector<size_t>& inputs = networkSources[network];
            string                previous;
            for ( size_t first = 0; first < inputs.size(); )
            {
                const hashed_string gate = VoxelSignalInternal::makeID( "g", gateCount++ );
                (void)def.addNode( gate, hashed_string( "Or" ) );
                const auto wireToGate = [&def, &gate]( const string& from, size_t port )
                {
                    string to( gate.c_str() );
                    to += VoxelSignalInternal::kGateInputArray[port];
                    (void)def.addWire( from, to );
                };
                size_t port = 0;
                if ( previous.empty() == false )
                    wireToGate( previous, port++ );
                for ( ; port < VoxelSignalInternal::kGateInputs && first < inputs.size(); ++port, ++first )
                {
                    string from( VoxelSignalInternal::makeID( "s", inputs[first] ).c_str() );
                    from += ".Active";
                    wireToGate( from, port );
                }
                previous = gate.c_str();
                previous += ".Out";
                networkOutputs[network] = gate;
            }
        }

        Gimmick circuit;
        if ( sources.empty() == false )
        {
            // 회로는 종류를 소유하지 않고 가리킨다 — 걸음마다 지역 레지스트리를 지으면 회로보다 먼저 사라진다.
            ValidationContext context;
            if ( circuit.populate( def, game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry(), context ) == false )
            {
                SW_LOG_ERROR_ID( "VoxelSignal.CircuitRejected", "[Voxel] the signal circuit of %# cells could not be built", static_cast<uint32>( cellCount ) );
                return;
            }
        }
        const auto isSourceOn = [this, &blocks, &feetCell]( size_t index )
        {
            const bool bOccupied = _cellList[index] == feetCell || _cellList[index] + VoxelCoord{ 0, 1, 0 } == feetCell;
            const bool bSensorOn = blocks[index] == _blocks._sensor && bOccupied;
            return blocks[index] == _blocks._leverOn || bSensorOn;
        };
        for ( const size_t index : sources )
        {
            _poweredCount += isSourceOn( index ) ? 1u : 0u;
            circuit.setTriggerValue( circuit.findNode( VoxelSignalInternal::makeID( "s", index ) ).value(), isSourceOn( index ) ? 1.0f : 0.0f );
        }
        if ( circuit.isBuilt() )
            circuit.step();

        const auto isNetworkOn = [&circuit, &networkOutputs]( int32 network )
        {
            const hashed_string& gate = networkOutputs[static_cast<size_t>( network )];
            return gate.empty() == false && circuit.getOutput( circuit.findNode( gate ).value(), 0 );
        };

        // 결과를 월드에 쓴다. 피스톤이 옮긴 회로 블록은 끝에서 목록에 반영한다.
        for ( size_t index = 0; index < cellCount; ++index )
        {
            if ( isWire( blocks[index] ) == false )
                continue;
            const bool bOn = isNetworkOn( networks[index] );
            _poweredCount += bOn ? 1u : 0u;
            (void)world.setBlock( _cellList[index], bOn ? _blocks._wireOn : _blocks._wire );
        }
        for ( size_t index = 0; index < cellCount; ++index )
        {
            const VoxelCoord&     coord   = _cellList[index];
            const VoxelBlockIndex current = world.getBlock( coord ); // 앞 피스톤이 옮겼을 수 있다
            const bool            bPiston = current == _blocks._piston || current == _blocks._pistonOn;
            if ( bPiston == false )
                continue;
            bool bPowered = false;
            collectNeighbors( index, neighbors );
            for ( const size_t other : neighbors )
            {
                bPowered = bPowered || ( isSource( blocks[other] ) && isSourceOn( other ) );
                bPowered = bPowered || ( isWire( blocks[other] ) && isNetworkOn( networks[other] ) );
            }
            _poweredCount += bPowered ? 1u : 0u;
            const bool bExtended = current == _blocks._pistonOn;
            if ( bPowered == bExtended )
                continue;
            const VoxelCoord      head{ coord._x, coord._y + 1, coord._z };
            const VoxelCoord      beyond{ coord._x, coord._y + 2, coord._z };
            const VoxelBlockIndex from   = world.getBlock( bPowered ? head : beyond );
            const VoxelBlockIndex target = world.getBlock( bPowered ? beyond : head );
            if ( isMovable( from ) && target == kVoxelAirBlock )
            {
                if ( world.setBlock( bPowered ? beyond : head, from ) == false )
                    continue;
                (void)world.setBlock( bPowered ? head : beyond, kVoxelAirBlock );
                outMovedList.push_back( head );
                outMovedList.push_back( beyond );
            }
            else if ( bPowered && from != kVoxelAirBlock )
            {
                continue; // 막혔거나 밀 수 없는 블록(기반암 · 유체)이면 접힌 채다
            }
            (void)world.setBlock( coord, bPowered ? _blocks._pistonOn : _blocks._piston );
        }
        for ( const VoxelCoord& coord : outMovedList )
        {
            notifyEdit( world, coord );
        }
    }

    void VoxelSignal::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        uint32 count = static_cast<uint32>( _cellList.size() );
        io.count( VoxelSignalInternal::kCellBytes, count );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
            _bEvaluated = SW_FALSE; // 되돌린 월드는 마지막 계산 뒤의 블록이 아닐 수 있다 — 다음 걸음이 다시 계산한다
        _cellList.resize( count );
        for ( VoxelCoord& coord : _cellList )
        {
            io.value( coord._x );
            io.value( coord._y );
            io.value( coord._z );
        }
    }
} // namespace sw
