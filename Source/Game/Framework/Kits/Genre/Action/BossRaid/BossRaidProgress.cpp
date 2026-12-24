#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidProgress.h"

#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"

namespace sw
{
    namespace
    {
        struct BossRaidProgressInternal
        {
            static constexpr int64 kSecondsPerWeek = 7 * 24 * 60 * 60;

            static constexpr const utf8* kWeekKey      = "week";
            static constexpr const utf8* kItemLevelKey = "itemLevel";
            static constexpr const utf8* kGoldKey      = "gold";
            static constexpr const utf8* kClearedKey   = "cleared";

            static void appendLine( string& inoutText, const utf8* key, int64 value )
            {
                inoutText += key;
                inoutText += "=";
                StringUtil::appendNumber( inoutText, value );
                inoutText += "\n";
            }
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

    BossRaidEntry BossRaidProgress::getEntry( const BossRaidCatalog& catalog, int32 gateIndex ) const
    {
        if ( _itemLevel < catalog.getGates()[static_cast<size_t>( gateIndex )]._requiredItemLevel )
            return BossRaidEntry::ItemLevelTooLow;
        const bool bPreviousMissing = gateIndex > 0 && isCleared( gateIndex - 1 ) == false;
        return bPreviousMissing ? BossRaidEntry::PreviousGateNotCleared : BossRaidEntry::Open;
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

    string BossRaidProgress::toText() const
    {
        using Internal = BossRaidProgressInternal;

        string text;
        Internal::appendLine( text, Internal::kWeekKey, _week );
        Internal::appendLine( text, Internal::kItemLevelKey, _itemLevel );
        Internal::appendLine( text, Internal::kGoldKey, _gold );
        Internal::appendLine( text, Internal::kClearedKey, _clearedMask );
        return text;
    }

    bool BossRaidProgress::fromText( string_view text )
    {
        using Internal = BossRaidProgressInternal;

        BossRaidProgress read;
        int32            lineCount = 0;
        for ( const string_view line : StringUtil::split( text, "\n" ) )
        {
            if ( line.empty() )
                continue;
            string_view key;
            string_view value;
            int64       number{ 0 };
            const bool  bPair = StringUtil::trySplitOnce( line, '=', key, value ) && StringUtil::parseInt64( value, number );
            if ( bPair == false || number < 0 )
                return false;
            ++lineCount;
            if ( key == Internal::kWeekKey )
                read._week = number;
            else if ( key == Internal::kItemLevelKey )
                read._itemLevel = static_cast<int32>( number );
            else if ( key == Internal::kGoldKey )
                read._gold = static_cast<int32>( number );
            else if ( key == Internal::kClearedKey )
                read._clearedMask = static_cast<uint32>( number );
            else
                return false;
        }
        if ( lineCount == 0 )
            return false;
        *this = read;
        return true;
    }
} // namespace sw
