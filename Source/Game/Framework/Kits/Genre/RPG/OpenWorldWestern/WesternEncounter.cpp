#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternEncounter.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"

namespace sw
{
    WesternEncounter::WesternEncounter( const WesternCatalog& catalog, const SpawnTable& table, uint32 seed )
        : _director{}
        , _pCatalog{ &catalog }
        , _pTable{ &table }
    {
        _director.initialize( &table, seed );
    }

    optional<WesternEncounter> WesternEncounter::make( const WesternCatalog& catalog, const SpawnTable& table, uint32 seed )
    {
        for ( const SpawnEntryDef& entry : table.getEntries() )
        {
            if ( catalog.findRaider( entry._id ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "WesternEncounter.EntryNotRaider", "[Western] 매복 구성 표의 항목 '%#' 은 서부극 카탈로그의 <Raider> 가 아니다 - 매복을 열 수 없다", entry._id.c_str() );
            return nullopt;
        }
        return WesternEncounter{ catalog, table, seed };
    }

    float32 WesternEncounter::update( GameSeconds frameTime )
    {
        (void)_director.update( frameTime.count() );
        _director.discardEvents(); // 선 습격자는 감독의 살아 있는 수에서 읽는다(불러온 판과 같은 길)
        float32 damagePerSecond = 0.0f;
        for ( const SpawnEntryDef& entry : _pTable->getEntries() )
        {
            const WesternRaiderDef* const pRaider = _pCatalog->findRaider( entry._id );
            if ( pRaider != nullptr ) // `make` 가 보았다 — 다시 읽힌 카탈로그에서 빠진 종류는 피해가 없다
                damagePerSecond += pRaider->_damagePerSecond * static_cast<float32>( _director.getAliveCount( entry._id ) );
        }
        return damagePerSecond * frameTime.count();
    }

    optional<int32> WesternEncounter::defeatOne()
    {
        vector<uint32> aliveList;
        _director.collectAliveSpawnIDs( aliveList );
        if ( aliveList.empty() )
            return nullopt;
        // 종류는 물러났다고 알리기 전에 읽는다 — 알린 뒤에는 감독의 살아 있는 목록에 없다.
        const SpawnEntryDef* const    pEntry  = _director.findAliveEntry( aliveList.front() );
        const WesternRaiderDef* const pRaider = pEntry != nullptr ? _pCatalog->findRaider( pEntry->_id ) : nullptr;
        if ( _director.notifyDespawned( aliveList.front() ) == false )
            return nullopt;
        _director.discardEvents(); // 물러남 알림은 쓰지 않는다(`update` 와 같다)
        return pRaider != nullptr ? pRaider->_reward : 0;
    }

    void WesternEncounter::serializeState( StateIO& io )
    {
        io.value( _director );
    }
} // namespace sw
