#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/FogOfWar.h"

#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

namespace sw
{
    void FogOfWar::reset( int32 width, int32 height )
    {
        _topology = GridTopology{ width, height };
        _listTeamCell.clear();
        _repaintTimer.clear();
    }

    void FogOfWar::ensureTeamCount( int32 teamCount )
    {
        while ( getTeamCount() < teamCount )
        {
            _listTeamCell.emplace_back( static_cast<size_t>( _topology.getCellCount() ), static_cast<uint8>( FogVisibility::Unexplored ) );
        }
    }

    bool FogOfWar::updateRepaintTimer( GameSeconds frameTime, Duration interval )
    {
        return _repaintTimer.updateRepeat( frameTime, interval, true );
    }

    void FogOfWar::repaint( const vector<Sight>& listSight )
    {
        vector<uint8*> listTeamData; // 워커가 쓸 칸의 시작. 벡터는 이 스레드에서만 만진다
        listTeamData.reserve( _listTeamCell.size() );
        for ( vector<uint8>& listCell : _listTeamCell )
        {
            listTeamData.push_back( listCell.data() );
        }
        const int32  width    = _topology._width;
        const int32  height   = _topology._height;
        const uint32 rowCount = static_cast<uint32>( getTeamCount() * height );
        // 항목은 (팀, 행)이다. 읽는 것: 시야원 목록. 쓰는 것: 제 팀 · 제 행의 칸. 칠하기는 늘 `Visible` 이라 시야원의 순서가 결과에 들지 않는다.
        const auto paintRows = [&listTeamData, &listSight, width, height]( uint32 start, uint32 end )
        {
            const int32 startRow = static_cast<int32>( start );
            const int32 endRow   = static_cast<int32>( end );
            for ( int32 row = startRow; row < endRow; ++row )
            {
                uint8* const pRow = listTeamData[static_cast<size_t>( row / height )] + static_cast<size_t>( row % height ) * static_cast<size_t>( width );
                for ( int32 x = 0; x < width; ++x )
                {
                    if ( pRow[x] == static_cast<uint8>( FogVisibility::Visible ) )
                        pRow[x] = static_cast<uint8>( FogVisibility::Explored );
                }
            }
            for ( const Sight& sight : listSight )
            {
                const int32   radius       = static_cast<int32>( sight._radius );
                const float32 sightSquared = sight._radius * sight._radius;
                const int32   minX         = MathUtil::max( 0, sight._center._x - radius );
                const int32   maxX         = MathUtil::min( width - 1, sight._center._x + radius );
                const int32   teamRow      = sight._team * height;
                const int32   minRow       = MathUtil::max( startRow, teamRow + MathUtil::max( 0, sight._center._y - radius ) );
                const int32   maxRow       = MathUtil::min( endRow - 1, teamRow + MathUtil::min( height - 1, sight._center._y + radius ) );
                for ( int32 row = minRow; row <= maxRow; ++row )
                {
                    uint8* const  pRow = listTeamData[static_cast<size_t>( sight._team )] + static_cast<size_t>( row - teamRow ) * static_cast<size_t>( width );
                    const float32 dy   = static_cast<float32>( row - teamRow - sight._center._y );
                    for ( int32 x = minX; x <= maxX; ++x )
                    {
                        const float32 dx = static_cast<float32>( x - sight._center._x );
                        if ( dx * dx + dy * dy <= sightSquared )
                            pRow[x] = static_cast<uint8>( FogVisibility::Visible );
                    }
                }
            }
        };
        TaskSubsystem::parallelFor( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), rowCount, ParallelSchedule::byCost(), paintRows );
    }

    FogVisibility FogOfWar::get( int32 team, const int2& cell ) const
    {
        const optional<size_t> cellIndex  = _topology.findOffset( cell );
        const bool             bKnownTeam = 0 <= team && team < getTeamCount();
        if ( bKnownTeam == false || cellIndex.has_value() == false )
            return FogVisibility::Unexplored;
        return static_cast<FogVisibility>( _listTeamCell[static_cast<size_t>( team )][*cellIndex] );
    }

    void FogOfWar::serializeState( StateIO& io )
    {
        io.list( _listTeamCell, sizeof( uint32 ), [&]( vector<uint8>& listCell )
        {
            io.value( listCell );
            if ( io.isWriting() )
                return;
            io.validate( listCell.size() == static_cast<size_t>( _topology.getCellCount() ) );
            for ( const uint8 visibility : listCell )
            {
                io.validate( visibility < static_cast<uint8>( FogVisibility::Count ) );
            }
        } );
        io.value( _repaintTimer );
    }

} // namespace sw
