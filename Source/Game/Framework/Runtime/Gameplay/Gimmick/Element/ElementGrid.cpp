#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementGrid.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

namespace sw
{
    namespace
    {
        constexpr int32  kMaxStatusValue     = 255;
        constexpr uint32 kCollectRowPerBlock = 8; ///< 스텝 규칙을 모을 때 한 블록이 훑는 행 수

        /** @brief @p table 에 있는 재질 번호면 true 입니다. */
        bool isMaterial( const ElementRuleCatalog& table, int32 material )
        {
            return VectorUtil::isValidIndex( table.getMaterials(), material );
        }
    } // namespace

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

    ElementGrid::ElementGrid( int32 width, int32 height, const ElementRuleCatalog& table )
        : _listCell{}
        , _eventBuffer{}
        , _listPending{}
        , _floodSearch{}
        , _pTable{ &table }
        , _timestep{ table.getStepTime(), 1.0f }
        , _wind{}
        , _topology{ width, height }
        , _stepCount{ 0 }
    {
        _listCell.resize( static_cast<size_t>( _topology.getCellCount() ) );
    }

    optional<ElementGrid> ElementGrid::make( int32 width, int32 height, const ElementRuleCatalog& table )
    {
        const bool bValid = 1 <= width && 1 <= height && table.getMaterials().empty() == false && 0.0f < table.getStepTime();
        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "ElementGrid.ElementGridRefusedSizeX", "ElementGrid: refused - size %#x%# (both need 1 or more), table (needs a material and a step time above 0)", width, height );
            return nullopt;
        }
        return ElementGrid{ width, height, table };
    }

    void ElementGrid::setMaterial( const int2& cell, int32 material )
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        if ( cellIndex.has_value() == false )
            return;
        // 표 밖 번호를 자르지 않는다 — 스텝이 재질 정의를 그 번호로 읽는다.
        if ( isMaterial( *_pTable, material ) == false )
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
        return cellIndex.has_value() && _pTable->hasFlag( _listCell[*cellIndex]._material, flag );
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
        cell._arrStatusValue[status] = def._mode == ElementStatusMode::Countdown
                                         ? static_cast<uint8>( MathUtil::clamp( def._steps, 1, kMaxStatusValue ) )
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
        const bool            bValid    = cellIndex.has_value() && VectorUtil::isValidIndex( _pTable->getStimuli(), stimulus );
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
            _floodSearch.visit( *cellIndex, constant::InvalidIndex::kInt32 );
            while ( _floodSearch.hasNext() )
            {
                const int32 currentIndex = _floodSearch.popNext();
                const int2  current      = _topology.toCell( currentIndex );
                addStatus( _listCell[static_cast<size_t>( currentIndex )], rule._floodStatus );
                pushEvent( rule._event, current );
                for ( int32 neighbor = 0; neighbor < GridTopology::kOrthogonalCount; ++neighbor )
                {
                    const optional<int32> foundNext = _topology.findIndex( GridTopology::getNeighbor( current, neighbor ) );
                    if ( foundNext.has_value() == false )
                        continue;
                    const int32 nextIndex = *foundNext;
                    if ( _floodSearch.isVisited( nextIndex ) || _pTable->hasFlag( _listCell[static_cast<size_t>( nextIndex )]._material, *rule._floodThrough ) == false )
                        continue;
                    _floodSearch.visit( nextIndex, currentIndex );
                }
            }
            return static_cast<int32>( _floodSearch.getVisitOrder().size() );
        }
        return 0;
    }

    void ElementGrid::collectSpread( const ElementStepRule& rule, int32 ruleIndex, const int2& position, vector<PendingChange>& outListPending ) const
    {
        const bool bWind = rule._pattern == ElementSpreadPattern::Wind && ( _wind._x != 0 || _wind._y != 0 );
        if ( bWind )
        {
            outListPending.push_back( PendingChange{
                int2{ position._x + _wind._x, position._y + _wind._y },
                ruleIndex
            } );
            if ( rule._bCrosswind == SW_TRUE )
            {
                outListPending.push_back( PendingChange{
                    int2{ position._x - _wind._y, position._y + _wind._x },
                    ruleIndex
                } );
                outListPending.push_back( PendingChange{
                    int2{ position._x + _wind._y, position._y - _wind._x },
                    ruleIndex
                } );
            }
            return;
        }
        for ( int32 neighbor = 0; neighbor < GridTopology::kOrthogonalCount; ++neighbor )
        {
            outListPending.push_back( PendingChange{
                GridTopology::getNeighbor( position, neighbor ),
                ruleIndex } );
        }
    }

    void ElementGrid::advanceStatusTimers( TaskSubsystem* pTasks )
    {
        // 읽는 것: 규칙표. 쓰는 것: 제 셀.
        const vector<ElementStatusDef>& listStatus = _pTable->getStatuses();
        TaskSubsystem::parallelFor( pTasks, span<Cell>( _listCell ), ParallelSchedule::byCost(), [&listStatus]( uint32, Cell& cell )
        {
            for ( size_t status = 0; status < listStatus.size(); ++status )
            {
                if ( ( cell._statusBits & ( 1u << status ) ) == 0 )
                    continue;
                uint8& value = cell._arrStatusValue[status];
                if ( listStatus[status]._mode == ElementStatusMode::Age )
                {
                    if ( value < kMaxStatusValue )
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
        } );
    }

    /** @brief 스텝 규칙 종류 하나입니다. 종류를 더하면 `find` 의 한 줄과 그 줄이 가리키는 함수만 더한다 — 규칙은 이 줄의 주소를 든다. */
    struct ElementStepRuleOps
    {
        using Cell            = ElementGrid::Cell;
        using PendingChange   = ElementGrid::PendingChange;
        using CollectFunction = void ( * )( const ElementGrid& grid, const ElementStepRule& rule, int32 ruleIndex, const int2& position, int32 value, vector<PendingChange>& outListPending );
        using ApplyFunction   = void ( * )( ElementGrid& grid, const ElementStepRule& rule, Cell& cell, const int2& position );

        const utf8*     _pElementName; ///< `<Step>` 안의 원소 이름
        CollectFunction _pCollect;     ///< 규칙의 상태가 붙은 셀 하나(자리 · 상태 값)의 변화를 모은다. 지금 상태만 읽으므로 워커에서 돈다
        ApplyFunction   _pApply;       ///< 모은 것 하나를 적용한다. 앞의 것이 바꾼 셀은 다시 확인한다

        static void collectExpire( const ElementGrid& grid, const ElementStepRule& rule, int32 ruleIndex, const int2& position, int32 value, vector<PendingChange>& outListPending )
        {
            const ElementRuleCatalog::MaterialDef& material = grid._pTable->getMaterials()[static_cast<size_t>( grid.getMaterial( position ) )];
            // 재질이 수명 수치를 적지 않았으면 이 상태는 그 재질에서 끝나지 않는다.
            const optional<int32> steps = material.getParam( rule._stepsParam );
            if ( steps.has_value() && value >= *steps )
                outListPending.push_back( PendingChange{ position, ruleIndex } );
        }

        static void collectConvert( const ElementGrid& grid, const ElementStepRule& rule, int32 ruleIndex, const int2& position, int32 /*value*/, vector<PendingChange>& outListPending )
        {
            for ( int32 neighbor = 0; neighbor < GridTopology::kOrthogonalCount; ++neighbor )
            {
                const int2             next      = GridTopology::getNeighbor( position, neighbor );
                const optional<size_t> nextIndex = grid._topology.findOffset( next );
                if ( nextIndex.has_value() && rule._material == static_cast<int32>( grid._listCell[*nextIndex]._material ) )
                    outListPending.push_back( PendingChange{ next, ruleIndex } );
            }
        }

        static void collectSpreadRule( const ElementGrid& grid, const ElementStepRule& rule, int32 ruleIndex, const int2& position, int32 value, vector<PendingChange>& outListPending )
        {
            if ( value >= rule._after )
                grid.collectSpread( rule, ruleIndex, position, outListPending );
        }

        static void applyExpire( ElementGrid& grid, const ElementStepRule& rule, Cell& cell, const int2& position )
        {
            cell           = Cell{};
            cell._material = static_cast<uint8>( rule._setMaterial.value_or( 0 ) );
            grid.pushEvent( rule._event, position );
        }

        static void applyConvert( ElementGrid& grid, const ElementStepRule& rule, Cell& cell, const int2& position )
        {
            if ( rule._material != static_cast<int32>( cell._material ) )
                return;
            cell._material = static_cast<uint8>( rule._setMaterial.value_or( 0 ) );
            grid.pushEvent( rule._event, position );
        }

        static void applySpread( ElementGrid& grid, const ElementStepRule& rule, Cell& cell, const int2& position )
        {
            const bool bAlready   = ( cell._statusBits & ( 1u << static_cast<uint32>( *rule._status ) ) ) != 0;
            const bool bCanSpread = bAlready == false && rule._toFlag.has_value();
            if ( bCanSpread == false || grid._pTable->hasFlag( cell._material, *rule._toFlag ) == false )
                return;
            grid.addStatus( cell, rule._status );
            grid.pushEvent( rule._event, position );
        }

        static const ElementStepRuleOps* find( string_view elementName )
        {
            static constexpr ElementStepRuleOps kArrOp[] = {
                { "Expire",     &collectExpire,  &applyExpire}, // 상태가 재질 수치(`stepsParam`)만큼 오래되면 셀을 비우고 재질을 바꾼다(다 타서 맨땅이 됨)
                {"Convert",    &collectConvert, &applyConvert}, // 상태가 있는 셀의 네 이웃 중 `neighbor` 재질을 다른 재질로 바꾼다(열이 얼음을 녹임)
                { "Spread", &collectSpreadRule,  &applySpread}, // 상태가 `after` 스텝 지난 셀에서 이웃의 `to` 플래그 재질로 상태를 옮긴다(불이 번짐)
            };
            for ( const ElementStepRuleOps& ops : kArrOp )
            {
                if ( StringUtil::equals( elementName, ops._pElementName ) )
                    return &ops;
            }
            return nullptr;
        }
    };

    const ElementStepRuleOps* ElementGrid::findStepRuleOps( string_view elementName )
    {
        return ElementStepRuleOps::find( elementName );
    }

    void ElementGrid::collectStepChanges( TaskSubsystem* pTasks )
    {
        const vector<ElementStepRule>& listRule = _pTable->getStepRules();
        const uint32                   height   = static_cast<uint32>( _topology._height );
        // 항목은 (규칙, 행)이다. 읽는 것: 규칙표와 지금 셀(이 단계에 아무도 쓰지 않는다). 쓰는 것: 제 블록의 목록. 번호 순서로 이어 규칙 · 행 우선 순서가 그대로다.
        const auto collectRow = [this, &listRule, height]( uint32 index, vector<PendingChange>& outListPending )
        {
            const uint32           ruleIndex = index / height;
            const ElementStepRule& rule      = listRule[ruleIndex];
            for ( int32 x = 0; x < _topology._width; ++x )
            {
                const int2 position{ x, static_cast<int32>( index % height ) };
                if ( hasStatus( position, *rule._status ) )
                    rule._pOps->_pCollect( *this, rule, static_cast<int32>( ruleIndex ), position, getStatusValue( position, *rule._status ), outListPending );
            }
        };
        _listPending = TaskSubsystem::parallelCollect<PendingChange>( pTasks, static_cast<uint32>( listRule.size() ) * height, kCollectRowPerBlock, collectRow );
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
            rule._pOps->_pApply( *this, rule, _listCell[*cellIndex], change._cell );
        }
    }

    void ElementGrid::step()
    {
        TaskSubsystem* const pTasks = GameInstanceSubsystem::findSubsystem<TaskSubsystem>();
        advanceStatusTimers( pTasks );
        collectStepChanges( pTasks );
        applyStepChanges();
        ++_stepCount;
    }

    int32 ElementGrid::update( GameSeconds frameTime )
    {
        const int32 stepCount = _timestep.consume( frameTime ).getCount();
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            step();
        }
        return stepCount;
    }

    void ElementGrid::pollEvents( vector<ElementEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    uint64 ElementGrid::computeStateHash() const
    {
        // 저장 바이트를 해시한다 — 칸을 따로 나열하면 저장에 더한 칸(고정 스텝 남은 시간)이 해시에서 빠진다.
        Archive archive;
        writeState( archive );
        Hasher builder;
        builder.add( archive.getData(), static_cast<size_t>( archive.getSize() ) );
        return builder.finish();
    }

    void ElementGrid::serializeState( StateIO& io )
    {
        io.expect( _topology._width );
        io.expect( _topology._height );
        if ( io.isOk() == false )
            return;
        // 크기는 make 의 것이어야 한다. 셀마다 `Cell::serializeState` 의 바이트(`Cell::kStateBytes`)가 있어야 한다
        if ( io.isReading() && io.validate( io.getArchive().hasBytesAvailable( static_cast<uint64>( _listCell.size() ) * Cell::kStateBytes ) ) == false )
            return;
        for ( Cell& cell : _listCell )
        {
            cell.serializeState( io );
            // 읽은 재질 번호로 정의를 읽으므로 이 표에 있어야 한다(표가 줄었거나 깨진 바이트).
            if ( io.isReading() && io.validate( isMaterial( *_pTable, cell._material ) ) == false )
                return;
        }
        io.value( _wind );
        io.value( _timestep );
        io.value( _stepCount );
        if ( io.isReading() )
        {
            _listPending.clear();
            _eventBuffer.clear();
        }
    }

} // namespace sw
