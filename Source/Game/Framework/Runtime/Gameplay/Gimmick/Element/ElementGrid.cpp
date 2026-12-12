#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementGrid.h"

#include "Core/Base/Constants.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct ElementGridInternal
        {

            static constexpr int32 kMaxStatusValue = 255;

            /** @brief @p table 에 있는 재질 번호면 true 입니다. */
            static bool isMaterial( const ElementRuleCatalog& table, int32 material ) { return 0 <= material && material < static_cast<int32>( table.getMaterials().size() ); }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void ElementGrid::Cell::serializeState( StateIO& io )
    {
        static_assert( kStateBytes == sizeof( Cell ), "Cell has a field that kStateBytes does not count (or padding) - update kStateBytes and this function together" );
        io.value( _material );
        io.value( _statusBits );
        for ( uint8& value : _arrStatusValue )
        {
            io.value( value );
        }
    }

    ElementGrid::ElementGrid()
        : _listCell{}
        , _eventBuffer{}
        , _listPending{}
        , _floodSearch{}
        , _pTable{ nullptr }
        , _timer{}
        , _wind{}
        , _topology{}
        , _stepCount{ 0 }
    {
    }

    bool ElementGrid::initialize( int32 width, int32 height, const ElementRuleCatalog& table )
    {
        const bool bValid = 1 <= width && 1 <= height && table.getMaterials().empty() == false && 0.0f < table.getStepTime();
        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "ElementGrid.ElementGridRefusedSizeX", "ElementGrid: refused - size %#x%# (both need 1 or more), table (needs a material and a step time above 0)", width, height );
            return false;
        }
        _pTable   = &table;
        _topology = GridTopology( width, height );
        _timer    = FixedStepTimer( table.getStepTime(), 1.0f );
        _listCell.clear();
        _listCell.resize( static_cast<size_t>( _topology.getCellCount() ) );
        _eventBuffer.clear();
        _wind      = int2{};
        _stepCount = 0;
        return true;
    }

    void ElementGrid::setMaterial( const int2& cell, int32 material )
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        if ( cellIndex.has_value() == false )
            return;
        // 표 밖 번호를 자르지 않는다 — 스텝이 재질 정의를 그 번호로 읽는다.
        if ( ElementGridInternal::isMaterial( *_pTable, material ) == false )
        {
            SW_LOG_ERROR_ID( "ElementGrid.MaterialNotInTable", "ElementGrid: material %# is not in the rule table (%# materials) - cell %#,%# keeps its material", material,
                             _pTable->getMaterials().size(), cell._x, cell._y );
            return;
        }
        Cell& target     = _listCell[*cellIndex];
        target           = Cell{};
        target._material = static_cast<uint8>( material );
    }

    int32 ElementGrid::getMaterial( const int2& cell ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        return cellIndex.has_value() ? _listCell[*cellIndex]._material : 0;
    }

    void ElementGrid::setWind( const int2& wind )
    {
        _wind = int2{ MathUtil::clamp( wind._x, -1, 1 ), MathUtil::clamp( wind._y, -1, 1 ) };
    }

    bool ElementGrid::hasStatus( const int2& cell, int32 status ) const
    {
        const optional<size_t> cellIndex      = _topology.findOffset( cell );
        const bool             bInvalidStatus = cellIndex.has_value() == false || status < 0 || status >= ElementRuleCatalog::kMaxStatusCount;
        if ( bInvalidStatus )
            return false;
        return ( _listCell[*cellIndex]._statusBits & ( 1u << static_cast<uint32>( status ) ) ) != 0;
    }

    int32 ElementGrid::getStatusValue( const int2& cell, int32 status ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        if ( cellIndex.has_value() == false || hasStatus( cell, status ) == false )
            return 0;
        return _listCell[*cellIndex]._arrStatusValue[status];
    }

    bool ElementGrid::hasFlag( const int2& cell, int32 flag ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        return _pTable != nullptr && cellIndex.has_value() && _pTable->hasFlag( _listCell[*cellIndex]._material, flag );
    }

    int32 ElementGrid::countStatus( int32 status ) const
    {
        int32 count = 0;
        for ( int32 y = 0; y < _topology._height; ++y )
        {
            for ( int32 x = 0; x < _topology._width; ++x )
            {
                count += hasStatus( int2{ x, y }, status ) ? 1 : 0;
            }
        }
        return count;
    }

    void ElementGrid::addStatus( Cell& cell, optional<int32> foundStatus ) const
    {
        const bool bKnownStatus = foundStatus.has_value() && 0 <= *foundStatus && *foundStatus < static_cast<int32>( _pTable->getStatuses().size() );
        if ( bKnownStatus == false )
            return;
        const int32             status = *foundStatus;
        const ElementStatusDef& def    = _pTable->getStatuses()[static_cast<size_t>( status )];
        cell._statusBits |= static_cast<uint8>( 1u << static_cast<uint32>( status ) );
        cell._arrStatusValue[status] = def._kind == ElementStatusKind::Countdown
                                         ? static_cast<uint8>( MathUtil::clamp( def._steps, 1, ElementGridInternal::kMaxStatusValue ) )
                                         : static_cast<uint8>( 0 );
    }

    void ElementGrid::removeStatus( Cell& cell, optional<int32> foundStatus ) const
    {
        const bool bStatusInRange = foundStatus.has_value() && 0 <= *foundStatus && *foundStatus < ElementRuleCatalog::kMaxStatusCount;
        if ( bStatusInRange == false )
            return;
        const int32 status = *foundStatus;
        cell._statusBits &= static_cast<uint8>( ~( 1u << static_cast<uint32>( status ) ) );
        cell._arrStatusValue[status] = 0;
    }

    bool ElementGrid::matchesRule( const Cell& cell, const ElementStimulusRule& rule ) const
    {
        const bool bMaterial = rule._material.has_value() == false || cell._material == *rule._material;
        const bool bFlag     = rule._flag.has_value() == false || _pTable->hasFlag( cell._material, *rule._flag );
        const bool bStatus   = rule._status.has_value() == false || ( cell._statusBits & ( 1u << static_cast<uint32>( *rule._status ) ) ) != 0;
        const bool bWithout  = rule._without.has_value() == false || ( cell._statusBits & ( 1u << static_cast<uint32>( *rule._without ) ) ) == 0;
        return bMaterial && bFlag && bStatus && bWithout;
    }

    void ElementGrid::pushEvent( const hashed_string& name, const int2& cell )
    {
        if ( name.empty() )
            return;
        ElementEvent event;
        event._name = name;
        event._cell = cell;
        _eventBuffer.push( event );
    }

    int32 ElementGrid::applyStimulus( const int2& cell, int32 stimulus )
    {
        const optional<int32> cellIndex = _topology.findIndex( cell );
        const bool            bValid    = _pTable != nullptr && cellIndex.has_value() && 0 <= stimulus && stimulus < static_cast<int32>( _pTable->getStimuli().size() );
        if ( bValid == false )
            return 0;
        Cell& target = _listCell[static_cast<size_t>( *cellIndex )];
        for ( const ElementStimulusRule& rule : _pTable->getStimuli()[static_cast<size_t>( stimulus )]._listRule )
        {
            if ( matchesRule( target, rule ) == false )
                continue;
            if ( rule._floodStatus.has_value() == false )
            {
                if ( rule._setMaterial.has_value() )
                    target._material = static_cast<uint8>( *rule._setMaterial );
                removeStatus( target, rule._removeStatus );
                addStatus( target, rule._addStatus );
                pushEvent( rule._event, cell );
                return 1;
            }
            // 너비 우선으로 이어진 셀(네 이웃, 이웃 순서 고정)에 상태를 붙인다. 이웃 순서가 고정이므로 알림 순서도 항상 같다.
            _floodSearch.begin( _topology.getCellCount() );
            _floodSearch.visit( *cellIndex, constant::invalid_index::kInt32 );
            while ( _floodSearch.hasNext() )
            {
                const int32 index   = _floodSearch.popNext();
                const int2  current = _topology.toCell( index );
                addStatus( _listCell[static_cast<size_t>( index )], rule._floodStatus );
                pushEvent( rule._event, current );
                for ( int32 neighbor = 0; neighbor < GridTopology::kOrthogonalCount; ++neighbor )
                {
                    const optional<int32> foundNext = _topology.findIndex( GridTopology::getNeighbor( current, neighbor ) );
                    if ( foundNext.has_value() == false )
                        continue;
                    const int32 nextIndex = *foundNext;
                    if ( _floodSearch.isVisited( nextIndex ) || _pTable->hasFlag( _listCell[static_cast<size_t>( nextIndex )]._material, *rule._floodThrough ) == false )
                        continue;
                    _floodSearch.visit( nextIndex, index );
                }
            }
            return static_cast<int32>( _floodSearch.getVisitOrder().size() );
        }
        return 0;
    }

    void ElementGrid::collectSpread( const ElementStepRule& rule, int32 ruleIndex, const int2& position )
    {
        const bool bWind = rule._pattern == ElementSpreadPattern::Wind && ( _wind._x != 0 || _wind._y != 0 );
        if ( bWind )
        {
            _listPending.push_back( PendingChange{
                int2{ position._x + _wind._x, position._y + _wind._y },
                ruleIndex
            } );
            if ( rule._bCrosswind == SW_TRUE )
            {
                _listPending.push_back( PendingChange{
                    int2{ position._x - _wind._y, position._y + _wind._x },
                    ruleIndex
                } );
                _listPending.push_back( PendingChange{
                    int2{ position._x + _wind._y, position._y - _wind._x },
                    ruleIndex
                } );
            }
            return;
        }
        for ( int32 neighbor = 0; neighbor < GridTopology::kOrthogonalCount; ++neighbor )
        {
            _listPending.push_back( PendingChange{
                GridTopology::getNeighbor( position, neighbor ),
                ruleIndex } );
        }
    }

    void ElementGrid::advanceStatusTimers()
    {
        const vector<ElementStatusDef>& listStatus = _pTable->getStatuses();
        for ( Cell& cell : _listCell )
        {
            for ( size_t status = 0; status < listStatus.size(); ++status )
            {
                if ( ( cell._statusBits & ( 1u << status ) ) == 0 )
                    continue;
                uint8& value = cell._arrStatusValue[status];
                if ( listStatus[status]._kind == ElementStatusKind::Age )
                {
                    if ( value < ElementGridInternal::kMaxStatusValue )
                        ++value;
                }
                else
                {
                    if ( value > 0 )
                        --value;
                    if ( value == 0 )
                        cell._statusBits &= static_cast<uint8>( ~( 1u << status ) );
                }
            }
        }
    }

    void ElementGrid::collectStepChanges()
    {
        const vector<ElementStepRule>& listRule = _pTable->getStepRules();
        _listPending.clear();
        for ( size_t ruleIndex = 0; ruleIndex < listRule.size(); ++ruleIndex )
        {
            const ElementStepRule& rule = listRule[ruleIndex];
            for ( int32 y = 0; y < _topology._height; ++y )
            {
                for ( int32 x = 0; x < _topology._width; ++x )
                {
                    const int2 position{ x, y };
                    if ( hasStatus( position, *rule._status ) == false )
                        continue;
                    const int32 value = getStatusValue( position, *rule._status );
                    switch ( rule._kind )
                    {
                        case ElementStepRuleKind::Expire:
                        {
                            const ElementMaterialDef& material = _pTable->getMaterials()[static_cast<size_t>( getMaterial( position ) )];
                            // 재질이 수명 수치를 적지 않았으면 이 상태는 그 재질에서 끝나지 않는다.
                            const optional<int32> steps = material.getParam( rule._stepsParam );
                            if ( steps.has_value() && value >= *steps )
                                _listPending.push_back( PendingChange{ position, static_cast<int32>( ruleIndex ) } );
                            break;
                        }
                        case ElementStepRuleKind::Convert:
                        {
                            for ( int32 neighbor = 0; neighbor < GridTopology::kOrthogonalCount; ++neighbor )
                            {
                                const int2             next      = GridTopology::getNeighbor( position, neighbor );
                                const optional<size_t> nextIndex = _topology.findOffset( next );
                                if ( nextIndex.has_value() && rule._material == static_cast<int32>( _listCell[*nextIndex]._material ) )
                                    _listPending.push_back( PendingChange{ next, static_cast<int32>( ruleIndex ) } );
                            }
                            break;
                        }
                        case ElementStepRuleKind::Spread:
                        {
                            if ( value >= rule._after )
                                collectSpread( rule, static_cast<int32>( ruleIndex ), position );
                            break;
                        }
                    }
                }
            }
        }
    }

    void ElementGrid::applyStepChanges()
    {
        const vector<ElementStepRule>& listRule = _pTable->getStepRules();
        for ( const PendingChange& change : _listPending )
        {
            const optional<size_t> cellIndex = _topology.findOffset( change._cell );
            if ( cellIndex.has_value() == false )
                continue;
            const ElementStepRule& rule = listRule[static_cast<size_t>( change._rule )];
            Cell&                  cell = _listCell[*cellIndex];
            switch ( rule._kind )
            {
                case ElementStepRuleKind::Expire:
                {
                    cell           = Cell{};
                    cell._material = static_cast<uint8>( rule._setMaterial.value_or( 0 ) );
                    pushEvent( rule._event, change._cell );
                    break;
                }
                case ElementStepRuleKind::Convert:
                {
                    if ( rule._material != static_cast<int32>( cell._material ) )
                        break;
                    cell._material = static_cast<uint8>( rule._setMaterial.value_or( 0 ) );
                    pushEvent( rule._event, change._cell );
                    break;
                }
                case ElementStepRuleKind::Spread:
                {
                    const bool bAlready   = ( cell._statusBits & ( 1u << static_cast<uint32>( *rule._status ) ) ) != 0;
                    const bool bCanSpread = bAlready == false && rule._toFlag.has_value();
                    if ( bCanSpread == false || _pTable->hasFlag( cell._material, *rule._toFlag ) == false )
                        break;
                    addStatus( cell, rule._status );
                    pushEvent( rule._event, change._cell );
                    break;
                }
            }
        }
    }

    void ElementGrid::step()
    {
        if ( _pTable == nullptr )
            return;
        advanceStatusTimers();
        collectStepChanges();
        applyStepChanges();
        ++_stepCount;
    }

    int32 ElementGrid::update( GameSeconds frameTime )
    {
        const int32 stepCount = _timer.consume( frameTime );
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            step();
        }
        return stepCount;
    }

    void ElementGrid::pollEvents( vector<ElementEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    uint64 ElementGrid::computeStateHash() const
    {
        Hasher builder;
        for ( const Cell& cell : _listCell )
        {
            builder.add( cell._material );
            builder.add( cell._statusBits );
            for ( const uint8 value : cell._arrStatusValue )
            {
                builder.add( value );
            }
        }
        builder.add( _wind._x );
        builder.add( _wind._y );
        builder.add( _stepCount );
        return builder.finish();
    }

    void ElementGrid::serializeState( StateIO& io )
    {
        io.expect( _topology._width );
        io.expect( _topology._height );
        if ( io.isOk() == false )
            return;
        // 크기는 initialize 의 것이어야 한다. 셀마다 `Cell::serializeState` 의 바이트(`Cell::kStateBytes`)가 있어야 한다
        if ( io.isReading() && io.check( io.getArchive().hasBytesAvailable( static_cast<uint64>( _listCell.size() ) * Cell::kStateBytes ) ) == false )
            return;
        for ( Cell& cell : _listCell )
        {
            cell.serializeState( io );
            // 읽은 재질 번호로 정의를 읽으므로 이 표에 있어야 한다(표가 줄었거나 깨진 바이트).
            if ( io.isReading() && io.check( ElementGridInternal::isMaterial( *_pTable, cell._material ) ) == false )
                return;
        }
        io.value( _wind );
        io.value( _timer );
        io.value( _stepCount );
        if ( io.isReading() )
        {
            _listPending.clear();
            _eventBuffer.clear();
        }
    }

} // namespace sw
