#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/FogOfWar.h"

#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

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
            _listTeamCell.emplace_back( static_cast<size_t>( _topology.getCellCount() ), static_cast<uint8>( RTSVisibility::Unexplored ) );
        }
    }

    bool FogOfWar::updateRepaintTimer( GameSeconds frameTime, Duration interval )
    {
        _repaintTimer.update( frameTime );
        if ( _repaintTimer.isActive() )
            return false;
        _repaintTimer.start( interval );
        return true;
    }

    void FogOfWar::beginRepaint()
    {
        for ( vector<uint8>& listCell : _listTeamCell )
        {
            for ( uint8& visibility : listCell )
            {
                if ( visibility == static_cast<uint8>( RTSVisibility::Visible ) )
                    visibility = static_cast<uint8>( RTSVisibility::Explored );
            }
        }
    }

    void FogOfWar::reveal( int32 team, const int2& center, float32 sight )
    {
        vector<uint8>& listCell     = _listTeamCell[static_cast<size_t>( team )];
        const int32    radius       = static_cast<int32>( sight );
        const float32  sightSquared = sight * sight;
        const int32    minX         = MathUtil::max( 0, center._x - radius );
        const int32    maxX         = MathUtil::min( _topology._width - 1, center._x + radius );
        const int32    maxY         = MathUtil::min( _topology._height - 1, center._y + radius );
        for ( int32 y = MathUtil::max( 0, center._y - radius ); y <= maxY; ++y )
        {
            for ( int32 x = minX; x <= maxX; ++x )
            {
                const float32 dx = static_cast<float32>( x - center._x );
                const float32 dy = static_cast<float32>( y - center._y );
                if ( dx * dx + dy * dy <= sightSquared )
                    listCell[static_cast<size_t>( _topology.toIndex( x, y ) )] = static_cast<uint8>( RTSVisibility::Visible );
            }
        }
    }

    RTSVisibility FogOfWar::get( int32 team, const int2& cell ) const
    {
        const optional<size_t> cellIndex  = _topology.findOffset( cell );
        const bool             bKnownTeam = 0 <= team && team < getTeamCount();
        if ( bKnownTeam == false || cellIndex.has_value() == false )
            return RTSVisibility::Unexplored;
        return static_cast<RTSVisibility>( _listTeamCell[static_cast<size_t>( team )][*cellIndex] );
    }

    void FogOfWar::serializeState( StateIO& io )
    {
        io.list( _listTeamCell, sizeof( uint32 ), [&]( vector<uint8>& listCell )
        {
            io.value( listCell );
            if ( io.isWriting() )
                return;
            io.check( listCell.size() == static_cast<size_t>( _topology.getCellCount() ) );
            for ( const uint8 visibility : listCell )
            {
                io.check( visibility <= static_cast<uint8>( RTSVisibility::Visible ) );
            }
        } );
        io.value( _repaintTimer );
    }

} // namespace sw
