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
            static constexpr size_t      kGateInputs                = 4;                          ///< `Or` 노드의 입력 A ~ D
            static constexpr const utf8* kArrGateInput[kGateInputs] = { ".A", ".B", ".C", ".D" }; ///< 배선 끝(`노드.입력`)의 입력 꼬리
            static constexpr int32       kNoNetwork                 = -1;                         ///< 전선이 아닌 칸
            static constexpr uint32      kCellBytes                 = sizeof( int32 ) * 3;

            static hashed_string makeID( const utf8* pPrefix, size_t index )
            {
                StringBuilder<constant::buffer::kMax64> name;
                name.append( pPrefix ).append( static_cast<uint32>( index ) );
                return hashed_string( name.c_str() );
            }

            static optional<size_t> findCell( const vector<VoxelCoord>& listCell, const VoxelCoord& coord )
            {
                for ( size_t index = 0; index < listCell.size(); ++index )
                {
                    if ( listCell[index] == coord )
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

            /** @brief 좌표 순으로 줄 세운 칸 번호 @p listOrder 에서 @p coord 의 칸을 찾습니다(걸음 안의 이웃 찾기, 칸마다 목록을 훑지 않는다). */
            static optional<size_t> findOrderedCell( const vector<VoxelCoord>& listCell, const vector<size_t>& listOrder, const VoxelCoord& coord )
            {
                const auto found = std::lower_bound( listOrder.begin(), listOrder.end(), coord, [&listCell]( size_t index, const VoxelCoord& value )
                { return isBefore( listCell[index], value ); } );
                if ( found == listOrder.end() || ( listCell[*found] == coord ) == false )
                    return nullopt;
                return *found;
            }
        };
    } // namespace

    VoxelSignal::VoxelSignal()
        : _blocks{}
        , _listCell{}
        , _listMovable{}
        , _listStepBlock{}
        , _listStepInput{}
        , _listLastInput{}
        , _listStepOrder{}
        , _poweredCount{ 0 }
        , _bEvaluated{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void VoxelSignal::setBlocks( const VoxelBlockCatalog& catalog )
    {
        _blocks = VoxelSignalBlocks{};
        _listMovable.assign( catalog.getBlocks().size() + 1, uint8{ 0 } ); // 번호는 공기(0) 다음부터다
        _bEvaluated = SW_FALSE;
        for ( const VoxelBlockDef& block : catalog.getBlocks() )
        {
            if ( block._index < _listMovable.size() )
                _listMovable[block._index] = block._bSolid && block._bBreakable ? uint8{ 1 } : uint8{ 0 };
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
        const optional<size_t> found   = VoxelSignalInternal::findCell( _listCell, coord );
        if ( bSignal && found.has_value() == false )
            _listCell.push_back( coord );
        else if ( bSignal == false && found.has_value() )
            _listCell.erase( _listCell.begin() + static_cast<ptrdiff_t>( *found ) );
    }

    void VoxelSignal::collectCells( const VoxelWorld& world )
    {
        clear();
        world.forEachStoredBlock( [this]( const VoxelCoord& coord, VoxelBlockIndex block )
        {
            if ( isSignalBlock( block ) )
                _listCell.push_back( coord );
        } );
        std::sort( _listCell.begin(), _listCell.end(), &VoxelSignalInternal::isBefore ); // 저장본 사전의 차례가 상태 바이트에 들지 않게
    }

    void VoxelSignal::clear()
    {
        _listCell.clear();
        _poweredCount = 0;
        _bEvaluated   = SW_FALSE;
    }

    void VoxelSignal::collectStepInputs( const VoxelWorld& world, const VoxelCoord& feetCell )
    {
        _listStepBlock.clear();
        _listStepInput.clear();
        for ( const VoxelCoord& coord : _listCell )
        {
            const VoxelBlockIndex block = world.getBlock( coord );
            _listStepBlock.push_back( block );
            _listStepInput.push_back( coord._x );
            _listStepInput.push_back( coord._y );
            _listStepInput.push_back( coord._z );
            _listStepInput.push_back( static_cast<int32>( block ) );
            if ( block == kVoxelAirBlock )
                continue;
            if ( block == _blocks._sensor )
            {
                const bool bOccupied = coord == feetCell || coord + VoxelCoord{ 0, 1, 0 } == feetCell;
                _listStepInput.push_back( bOccupied ? 1 : 0 );
            }
            else if ( block == _blocks._piston || block == _blocks._pistonOn )
            {
                _listStepInput.push_back( static_cast<int32>( world.getBlock( coord + VoxelCoord{ 0, 1, 0 } ) ) );
                _listStepInput.push_back( static_cast<int32>( world.getBlock( coord + VoxelCoord{ 0, 2, 0 } ) ) );
            }
        }
    }

    void VoxelSignal::step( VoxelWorld& world, const VoxelCoord& feetCell, vector<VoxelCoord>& outListMoved )
    {
        outListMoved.clear();
        if ( _listCell.empty() )
        {
            _poweredCount = 0;
            return;
        }

        // 같은 입력이면 같은 결과다. 회로(노드 이름 · 배선 글 · 묶음 채우기)를 걸음마다 다시 만들지 않고, 켜진 수는 마지막 계산 값을 둔다.
        collectStepInputs( world, feetCell );
        const bool bSameInputs = _bEvaluated == SW_TRUE && _listStepInput.size() == _listLastInput.size() && std::equal( _listStepInput.begin(), _listStepInput.end(), _listLastInput.begin() );
        if ( bSameInputs )
            return;
        std::swap( _listLastInput, _listStepInput );
        _bEvaluated   = SW_TRUE;
        _poweredCount = 0;

        const size_t                   cellCount = _listCell.size();
        const vector<VoxelBlockIndex>& listBlock = _listStepBlock;
        vector<int32>                  listNetwork( cellCount, VoxelSignalInternal::kNoNetwork );
        _listStepOrder.resize( cellCount );
        for ( size_t index = 0; index < cellCount; ++index )
        {
            _listStepOrder[index] = index;
        }
        std::sort( _listStepOrder.begin(), _listStepOrder.end(), [this]( size_t left, size_t right )
        { return VoxelSignalInternal::isBefore( _listCell[left], _listCell[right] ); } );

        const auto isWire = [this]( VoxelBlockIndex block )
        { return block != kVoxelAirBlock && ( block == _blocks._wire || block == _blocks._wireOn ); };
        const auto isSource = [this]( VoxelBlockIndex block )
        { return block != kVoxelAirBlock && ( block == _blocks._leverOff || block == _blocks._leverOn || block == _blocks._sensor ); };
        const auto collectNeighbors = [this]( size_t index, vector<size_t>& outList )
        {
            outList.clear();
            for ( int32 face = 0; face < kVoxelFaceCount; ++face )
            {
                const optional<size_t> other = VoxelSignalInternal::findOrderedCell( _listCell, _listStepOrder, _listCell[index] + getVoxelFaceOffset( static_cast<VoxelFace>( face ) ) );
                if ( other.has_value() )
                    outList.push_back( *other );
            }
        };

        // 전선 묶음마다 이어진 스위치 · 감지기를 모은다.
        vector<vector<size_t>> listNetworkSource;
        vector<size_t>         listNeighbor;
        for ( size_t start = 0; start < cellCount; ++start )
        {
            if ( isWire( listBlock[start] ) == false || listNetwork[start] >= 0 )
                continue;
            const int32    network = static_cast<int32>( listNetworkSource.size() );
            vector<size_t> listOpen{ start };
            listNetworkSource.emplace_back();
            listNetwork[start] = network;
            while ( listOpen.empty() == false )
            {
                const size_t current = listOpen.back();
                listOpen.pop_back();
                collectNeighbors( current, listNeighbor );
                for ( const size_t other : listNeighbor )
                {
                    if ( isSource( listBlock[other] ) )
                    {
                        VectorUtil::addUnique( listNetworkSource.back(), other );
                    }
                    else if ( isWire( listBlock[other] ) && listNetwork[other] < 0 )
                    {
                        listNetwork[other] = network;
                        listOpen.push_back( other );
                    }
                }
            }
        }

        // 스위치 · 감지기는 Trigger, 묶음은 Or(입력이 넷을 넘으면 잇는다) 노드다.
        GimmickDef            def;
        vector<size_t>        listSource;
        vector<hashed_string> listNetworkOutput( listNetworkSource.size() );
        for ( size_t index = 0; index < cellCount; ++index )
        {
            if ( isSource( listBlock[index] ) == false )
                continue;
            (void)def.addNode( VoxelSignalInternal::makeID( "s", index ), hashed_string( "Signal" ) );
            listSource.push_back( index );
        }
        size_t gateCount = 0;
        for ( size_t network = 0; network < listNetworkSource.size(); ++network )
        {
            const vector<size_t>& listInput = listNetworkSource[network];
            string                previous;
            for ( size_t first = 0; first < listInput.size(); )
            {
                const hashed_string gate = VoxelSignalInternal::makeID( "g", gateCount++ );
                (void)def.addNode( gate, hashed_string( "Or" ) );
                const auto wireToGate = [&def, &gate]( const string& from, size_t port )
                {
                    string to( gate.c_str() );
                    to += VoxelSignalInternal::kArrGateInput[port];
                    (void)def.addWire( from, to );
                };
                size_t port = 0;
                if ( previous.empty() == false )
                    wireToGate( previous, port++ );
                for ( ; port < VoxelSignalInternal::kGateInputs && first < listInput.size(); ++port, ++first )
                {
                    string from( VoxelSignalInternal::makeID( "s", listInput[first] ).c_str() );
                    from += ".Active";
                    wireToGate( from, port );
                }
                previous = gate.c_str();
                previous += ".Out";
                listNetworkOutput[network] = gate;
            }
        }

        Gimmick circuit;
        if ( listSource.empty() == false )
        {
            // 회로는 종류를 소유하지 않고 가리킨다 — 걸음마다 지역 레지스트리를 지으면 회로보다 먼저 사라진다.
            ValidationContext context;
            if ( circuit.populate( def, game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry(), context ) == false )
            {
                SW_LOG_ERROR_ID( "VoxelSignal.CircuitRejected", "[Voxel] the signal circuit of %# cells could not be built", static_cast<uint32>( cellCount ) );
                return;
            }
        }
        const auto isSourceOn = [this, &listBlock, &feetCell]( size_t index )
        {
            const bool bOccupied = _listCell[index] == feetCell || _listCell[index] + VoxelCoord{ 0, 1, 0 } == feetCell;
            const bool bSensorOn = listBlock[index] == _blocks._sensor && bOccupied;
            return listBlock[index] == _blocks._leverOn || bSensorOn;
        };
        for ( const size_t index : listSource )
        {
            _poweredCount += isSourceOn( index ) ? 1u : 0u;
            circuit.setTriggerValue( circuit.findNode( VoxelSignalInternal::makeID( "s", index ) ).value(), isSourceOn( index ) ? 1.0f : 0.0f );
        }
        if ( circuit.isBuilt() )
            circuit.step();

        const auto isNetworkOn = [&circuit, &listNetworkOutput]( int32 network )
        {
            const hashed_string& gate = listNetworkOutput[static_cast<size_t>( network )];
            return gate.empty() == false && circuit.getOutput( circuit.findNode( gate ).value(), 0 );
        };

        // 결과를 월드에 쓴다. 피스톤이 옮긴 회로 블록은 끝에서 목록에 반영한다.
        for ( size_t index = 0; index < cellCount; ++index )
        {
            if ( isWire( listBlock[index] ) == false )
                continue;
            const bool bOn = isNetworkOn( listNetwork[index] );
            _poweredCount += bOn ? 1u : 0u;
            (void)world.setBlock( _listCell[index], bOn ? _blocks._wireOn : _blocks._wire );
        }
        for ( size_t index = 0; index < cellCount; ++index )
        {
            const VoxelCoord&     coord   = _listCell[index];
            const VoxelBlockIndex current = world.getBlock( coord ); // 앞 피스톤이 옮겼을 수 있다
            const bool            bPiston = current == _blocks._piston || current == _blocks._pistonOn;
            if ( bPiston == false )
                continue;
            bool bPowered = false;
            collectNeighbors( index, listNeighbor );
            for ( const size_t other : listNeighbor )
            {
                bPowered = bPowered || ( isSource( listBlock[other] ) && isSourceOn( other ) );
                bPowered = bPowered || ( isWire( listBlock[other] ) && isNetworkOn( listNetwork[other] ) );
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
                outListMoved.push_back( head );
                outListMoved.push_back( beyond );
            }
            else if ( bPowered && from != kVoxelAirBlock )
            {
                continue; // 막혔거나 밀 수 없는 블록(기반암 · 유체)이면 접힌 채다
            }
            (void)world.setBlock( coord, bPowered ? _blocks._pistonOn : _blocks._piston );
        }
        for ( const VoxelCoord& coord : outListMoved )
        {
            notifyEdit( world, coord );
        }
    }

    void VoxelSignal::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        uint32 count = static_cast<uint32>( _listCell.size() );
        io.count( VoxelSignalInternal::kCellBytes, count );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
            _bEvaluated = SW_FALSE; // 되돌린 월드는 마지막 계산 뒤의 블록이 아닐 수 있다 — 다음 걸음이 다시 계산한다
        _listCell.resize( count );
        for ( VoxelCoord& coord : _listCell )
        {
            io.value( coord._x );
            io.value( coord._y );
            io.value( coord._z );
        }
    }
} // namespace sw
