#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidProgress.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct BossRaidProgressInternal
        {
            static constexpr int64 kSecondsPerWeek = int64{ 7 } * 24 * 60 * 60;
        };
    } // namespace

    void BossRaidProgress::reset( const BossRaidCatalog& catalog )
    {
        _week        = 0;
        _itemLevel   = catalog.getRules()._startItemLevel;
        _gold        = 0;
        _clearedMask = 0;
    }

    void BossRaidProgress::advanceTo( const BossRaidCatalog& catalog, int64 unixSeconds )
    {
        const int64 offset = static_cast<int64>( catalog.getRules()._weekResetOffset.toSeconds() );
        const int64 week   = ( unixSeconds - offset ) / BossRaidProgressInternal::kSecondsPerWeek;
        if ( week == _week )
            return;
        _week        = week;
        _clearedMask = 0;
    }

    BossRaidEntryResult BossRaidProgress::getEntry( const BossRaidCatalog& catalog, int32 gateIndex ) const
    {
        if ( _itemLevel < catalog.getGates()[static_cast<size_t>( gateIndex )]._requiredItemLevel )
            return BossRaidEntryResult::ItemLevelTooLow;
        const bool bPreviousMissing = gateIndex > 0 && isCleared( gateIndex - 1 ) == false;
        return bPreviousMissing ? BossRaidEntryResult::PreviousGateNotCleared : BossRaidEntryResult::Open;
    }

    bool BossRaidProgress::settleClear( const BossRaidCatalog& catalog, int32 gateIndex )
    {
        if ( isCleared( gateIndex ) )
            return false;
        const BossRaidGateDef& gate = catalog.getGates()[static_cast<size_t>( gateIndex )];
        _clearedMask |= 1u << static_cast<uint32>( gateIndex );
        _gold += gate._weeklyGold;
        _itemLevel += gate._itemLevelReward;
        return true;
    }

    bool BossRaidProgress::isCleared( int32 gateIndex ) const
    {
        return ( _clearedMask & ( 1u << static_cast<uint32>( gateIndex ) ) ) != 0;
    }

    void BossRaidProgress::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.reflected( *this );
        // 파일은 바깥 입력이다.
        const bool bNonNegative = 0 <= _week && 0 <= _itemLevel && 0 <= _gold;
        (void)io.validate( bNonNegative );
        io.end();
    }
} // namespace sw
