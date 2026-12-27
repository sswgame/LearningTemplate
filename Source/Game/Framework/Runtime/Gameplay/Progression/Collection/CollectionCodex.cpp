#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectionCodex.h"

#include "Core/String/StringBuilder.h"

#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"

namespace sw
{
    bool CollectionCodex::isFound( const PlayerStats& stats, const hashed_string& entryStatID )
    {
        return stats.getCount( entryStatID ) > 0;
    }

    uint32 CollectionCodex::countFound( const PlayerStats& stats ) const
    {
        uint32 found = 0;
        for ( const CodexEntry& entry : _listEntry )
        {
            found += isFound( stats, entry._statID ) ? 1u : 0u;
        }
        return found;
    }

    bool CollectionCodex::record( PlayerStats& stats, const hashed_string& entryStatID, const hashed_string& regionStatID ) const
    {
        if ( isFound( stats, entryStatID ) || stats.increment( entryStatID ) == false )
            return false;
        // 지역 수는 다시 센 값이라 통계가 어긋나지 않는다. 최대 통계라 되풀이해 올려도 같다.
        (void)stats.submit( regionStatID, static_cast<float64>( countFound( stats ) ) );
        return true;
    }

    string CollectionCodex::composePage( const PlayerStats& stats, string_view regionName ) const
    {
        StringBuilder page;
        page.append( regionName ).append( ' ' ).append( countFound( stats ) ).append( '/' ).append( static_cast<uint32>( _listEntry.size() ) );
        for ( const CodexEntry& entry : _listEntry )
        {
            page.append( "  " );
            if ( isFound( stats, entry._statID ) )
                page.append( entry._name.c_str() );
            else
                page.append( "???" );
        }
        return page.toString();
    }
} // namespace sw
