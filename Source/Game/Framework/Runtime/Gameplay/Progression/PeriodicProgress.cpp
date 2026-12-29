#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct PeriodicProgressInternal
        {
            /** @brief 1970-01-01 이 목요일이라 3 을 더하면 주 경계가 월요일이다. */
            static int64 computeWeek( int64 day ) { return ( day + 3 ) / 7; }

            static bool isExpired( ResetPeriod period, int64 previousDay, int64 day )
            {
                return period == ResetPeriod::Daily || ( period == ResetPeriod::Weekly && computeWeek( previousDay ) != computeWeek( day ) );
            }
        };
    } // namespace

    int32 NamedCount::get( const vector<NamedCount>& list, const hashed_string& id )
    {
        const NamedCount* pEntry = VectorUtil::findBy<&NamedCount::_id>( list, id );
        return pEntry != nullptr ? pEntry->_count : 0;
    }

    int32& NamedCount::edit( vector<NamedCount>& list, const hashed_string& id )
    {
        NamedCount* pEntry = VectorUtil::findBy<&NamedCount::_id>( list, id );
        if ( pEntry != nullptr )
            return pEntry->_count;
        list.push_back( NamedCount{ id, 0 } );
        return list.back()._count;
    }

    const AllowanceDef* PeriodicProgressRules::findAllowance( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&AllowanceDef::_id>( _listAllowance, id );
    }

    const MissionDef* PeriodicProgressRules::findMission( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&MissionDef::_id>( _listMission, id );
    }

    int64 PeriodicProgress::computeDay( int64 unixSeconds, int32 resetHour )
    {
        return ( unixSeconds - static_cast<int64>( resetHour ) * constant::time::kSecondsPerHour ) / constant::time::kSecondsPerDay;
    }

    void PeriodicProgress::advanceDay( const PeriodicProgressRules& rules, int64 day )
    {
        if ( day <= _day )
            return;
        const int64 previous  = _day;
        _day                  = day;
        const bool  bInSeason = rules._seasonDays > 0 && day >= rules._seasonFirstDay;
        const int64 season    = bInSeason ? ( day - rules._seasonFirstDay ) / rules._seasonDays : kNever;
        if ( season != _season )
        {
            _season            = season;
            _seasonPoints      = 0;
            _seasonClaimedRank = 0;
        }
        for ( const AllowanceDef& def : rules._listAllowance )
        {
            if ( PeriodicProgressInternal::isExpired( def._period, previous, day ) == false )
                continue;
            if ( def._restCap > 0 && previous != kNever )
            {
                // 지난 주기에 남긴 양에, 들어오지 않고 지나간 주기의 횟수를 더한다. 처음 연 날은 이월이 없다.
                const int64 periodCount = def._period == ResetPeriod::Weekly ? PeriodicProgressInternal::computeWeek( day ) - PeriodicProgressInternal::computeWeek( previous ) : day - previous;
                const int64 unused      = getRemaining( rules, def._id ) + ( periodCount - 1 ) * def._limit;

                NamedCount::edit( _listRested, def._id ) = static_cast<int32>( MathUtil::min<int64>( unused, def._restCap ) );
            }
            NamedCount::edit( _listUsed, def._id ) = 0;
        }
        for ( const MissionDef& def : rules._listMission )
        {
            if ( PeriodicProgressInternal::isExpired( def._period, previous, day ) == false )
                continue;
            NamedCount::edit( _listProgress, def._id ) = 0;
            VectorUtil::removeIf( _listClaimed, [&def]( const hashed_string& claimed )
            { return claimed == def._id; } );
        }
    }

    int32 PeriodicProgress::getRemaining( const PeriodicProgressRules& rules, const hashed_string& allowanceID ) const
    {
        const AllowanceDef* pDef = rules.findAllowance( allowanceID );
        if ( pDef == nullptr )
            return 0;
        const int32 rested = MathUtil::min( pDef->_restCap, NamedCount::get( _listRested, allowanceID ) ); // 데이터의 상한이 줄었으면 줄인 만큼만 인정한다
        return MathUtil::max( 0, pDef->_limit + rested - NamedCount::get( _listUsed, allowanceID ) );
    }

    bool PeriodicProgress::trySpend( const PeriodicProgressRules& rules, const hashed_string& allowanceID, int32 amount )
    {
        if ( amount <= 0 || getRemaining( rules, allowanceID ) < amount )
            return false;
        NamedCount::edit( _listUsed, allowanceID ) += amount;
        return true;
    }

    void PeriodicProgress::addStat( const PeriodicProgressRules& rules, const hashed_string& stat, int32 amount )
    {
        if ( amount <= 0 )
            return;
        for ( const MissionDef& def : rules._listMission )
        {
            if ( def._statID != stat )
                continue;
            int32& progress = NamedCount::edit( _listProgress, def._id );
            progress        = MathUtil::min( def._goal, progress + MathUtil::min( def._goal, amount ) );
        }
    }

    bool PeriodicProgress::tryClaim( const PeriodicProgressRules& rules, const hashed_string& missionID )
    {
        const MissionDef* pDef     = rules.findMission( missionID );
        const bool        bReached = pDef != nullptr && NamedCount::get( _listProgress, missionID ) >= pDef->_goal;
        if ( bReached == false || VectorUtil::contains( _listClaimed, missionID ) )
            return false;
        _listClaimed.push_back( missionID );
        if ( pDef->_title.empty() == false && hasTitle( pDef->_title ) == false )
            _listTitle.push_back( pDef->_title );
        return true;
    }

    optional<hashed_string> PeriodicProgress::tryClaimDailyCheckIn( const PeriodicProgressRules& rules )
    {
        const bool bNothingToGive = rules._listCheckInReward.empty() || _day < 0;
        if ( bNothingToGive || _lastCheckInDay == _day )
            return nullopt;
        _lastCheckInDay    = _day;
        const size_t index = static_cast<size_t>( _checkInCount ) % rules._listCheckInReward.size();
        ++_checkInCount;
        return rules._listCheckInReward[index];
    }

    int32 PeriodicProgress::claimIdle( const PeriodicProgressRules& rules, int64 unixSeconds )
    {
        if ( _idleClaimedAt < 0 )
        {
            _idleClaimedAt = unixSeconds;
            return 0;
        }
        const int64 cap     = static_cast<int64>( rules._idleCapHours ) * constant::time::kSecondsPerHour;
        const int64 elapsed = MathUtil::min( unixSeconds - _idleClaimedAt, cap );
        const int64 amount  = elapsed > 0 ? elapsed * rules._idlePerHour / constant::time::kSecondsPerHour : 0;
        if ( amount > 0 )
            _idleClaimedAt = unixSeconds;
        return static_cast<int32>( MathUtil::min<int64>( amount, MathUtil::kMaxInt32 ) );
    }

    void PeriodicProgress::addSeasonPoints( const PeriodicProgressRules& rules, int32 amount )
    {
        if ( _season == kNever || amount <= 0 )
            return;
        const int32 cap = static_cast<int32>( rules._listSeasonReward.size() ) * rules._seasonPointsPerRank;
        _seasonPoints   = MathUtil::min( cap, _seasonPoints + MathUtil::min( cap, amount ) );
    }

    int32 PeriodicProgress::getSeasonRank( const PeriodicProgressRules& rules ) const
    {
        const int32 lastRank = static_cast<int32>( rules._listSeasonReward.size() );
        return rules._seasonPointsPerRank > 0 ? MathUtil::min( lastRank, _seasonPoints / rules._seasonPointsPerRank ) : 0;
    }

    optional<hashed_string> PeriodicProgress::tryClaimSeasonReward( const PeriodicProgressRules& rules )
    {
        if ( _seasonClaimedRank >= getSeasonRank( rules ) )
            return nullopt;
        return rules._listSeasonReward[static_cast<size_t>( _seasonClaimedRank++ )];
    }

    bool PeriodicProgress::hasTitle( const hashed_string& title ) const
    {
        return VectorUtil::contains( _listTitle, title );
    }
} // namespace sw
