#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectionCodex.h"

#include "Engine/Text/Localization/LocalizedText.h"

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

    string_view CollectionCodex::getSpeakerKey()
    {
        return SW_LOCKEYREF( "CollectionCodex", "Speaker" );
    }

    string CollectionCodex::composePage( const PlayerStats& stats, string_view regionName ) const
    {
        // 지역 · 수집품 이름은 데이터의 현지화 원문(키)이다. 한 글로 이어 붙이면 키가 아니게 되어 풀리지 않으므로 메시지와 `join` 으로 넣는다.
        vector<string> listText;
        listText.reserve( _listEntry.size() + 1 );
        listText.push_back( SW_LOCALIZED_MESSAGE( "CollectionCodex", "RegionCount" )
                                .addKey( "region", regionName )
                                .addInteger( "found", countFound( stats ) )
                                .addInteger( "total", static_cast<int64>( _listEntry.size() ) )
                                .str() );
        for ( const CodexEntry& entry : _listEntry )
        {
            listText.push_back( isFound( stats, entry._statID ) ? entry._name : LocalizedMessage::literal( kHiddenName ) );
        }
        return LocalizedMessage::join( "  ", listText );
    }
} // namespace sw
