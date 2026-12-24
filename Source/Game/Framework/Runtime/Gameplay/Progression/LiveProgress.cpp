#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/LiveProgress.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct LiveProgressInternal
        {
            /** @brief 1970-01-01 이 목요일이라 3 을 더하면 주 경계가 월요일이다. */
            static int64 computeWeek( int64 day ) { return ( day + 3 ) / 7; }

            static bool isExpired( LivePeriod period, int64 previousDay, int64 day )
            {
                return period == LivePeriod::Daily || ( period == LivePeriod::Weekly && computeWeek( previousDay ) != computeWeek( day ) );
            }
        };
    } // namespace

    int32 NamedCount::get( const vector<NamedCount>& list, const hashed_string& id )
    {
        for ( const NamedCount& entry : list )
        {
            if ( entry._id == id )
                return entry._count;
        }
        return 0;
    }

    int32& NamedCount::edit( vector<NamedCount>& list, const hashed_string& id )
    {
        for ( NamedCount& entry : list )
        {
            if ( entry._id == id )
                return entry._count;
        }
        list.push_back( NamedCount{ id, 0 } );
        return list.back()._count;
    }

    const AllowanceDef* LiveProgressRules::findAllowance( const hashed_string& id ) const
    {
        for ( const AllowanceDef& def : _listAllowance )
        {
            if ( def._id == id )
                return &def;
        }
        return nullptr;
    }

    const MissionDef* LiveProgressRules::findMission( const hashed_string& id ) const
    {
        for ( const MissionDef& def : _listMission )
        {
            if ( def._id == id )
                return &def;
        }
        return nullptr;
    }

    int64 LiveProgress::computeDay( int64 unixSeconds, int32 resetHour )
    {
        return ( unixSeconds - static_cast<int64>( resetHour ) * kSecondsPerHour ) / kSecondsPerDay;
    }

    void LiveProgress::advanceDay( const LiveProgressRules& rules, int64 day )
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
            if ( LiveProgressInternal::isExpired( def._period, previous, day ) )
                NamedCount::edit( _listUsed, def._id ) = 0;
        }
        for ( const MissionDef& def : rules._listMission )
        {
            if ( LiveProgressInternal::isExpired( def._period, previous, day ) == false )
                continue;
            NamedCount::edit( _listProgress, def._id ) = 0;
            VectorUtil::removeIf( _listClaimed, [&def]( const hashed_string& claimed )
            { return claimed == def._id; } );
        }
    }

    int32 LiveProgress::getRemaining( const LiveProgressRules& rules, const hashed_string& allowanceID ) const
    {
        const AllowanceDef* pDef = rules.findAllowance( allowanceID );
        return pDef != nullptr ? MathUtil::max( 0, pDef->_limit - NamedCount::get( _listUsed, allowanceID ) ) : 0;
    }

    bool LiveProgress::trySpend( const LiveProgressRules& rules, const hashed_string& allowanceID, int32 amount )
    {
        if ( amount <= 0 || getRemaining( rules, allowanceID ) < amount )
            return false;
        NamedCount::edit( _listUsed, allowanceID ) += amount;
        return true;
    }

    void LiveProgress::addStat( const LiveProgressRules& rules, const hashed_string& stat, int32 amount )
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

    bool LiveProgress::tryClaim( const LiveProgressRules& rules, const hashed_string& missionID )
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

    optional<hashed_string> LiveProgress::tryAttend( const LiveProgressRules& rules )
    {
        const bool bNothingToGive = rules._listAttendanceReward.empty() || _day < 0;
        if ( bNothingToGive || _attendedDay == _day )
            return nullopt;
        _attendedDay       = _day;
        const size_t index = static_cast<size_t>( _attendanceDays ) % rules._listAttendanceReward.size();
        ++_attendanceDays;
        return rules._listAttendanceReward[index];
    }

    int32 LiveProgress::claimIdle( const LiveProgressRules& rules, int64 unixSeconds )
    {
        if ( _idleClaimedAt < 0 )
        {
            _idleClaimedAt = unixSeconds;
            return 0;
        }
        const int64 cap     = static_cast<int64>( rules._idleCapHours ) * kSecondsPerHour;
        const int64 elapsed = MathUtil::min( unixSeconds - _idleClaimedAt, cap );
        const int64 amount  = elapsed > 0 ? elapsed * rules._idlePerHour / kSecondsPerHour : 0;
        if ( amount > 0 )
            _idleClaimedAt = unixSeconds;
        return static_cast<int32>( MathUtil::min<int64>( amount, MathUtil::kMaxInt32 ) );
    }

    void LiveProgress::addSeasonPoints( const LiveProgressRules& rules, int32 amount )
    {
        if ( _season == kNever || amount <= 0 )
            return;
        const int32 cap = static_cast<int32>( rules._listSeasonReward.size() ) * rules._seasonPointsPerRank;
        _seasonPoints   = MathUtil::min( cap, _seasonPoints + MathUtil::min( cap, amount ) );
    }

    int32 LiveProgress::getSeasonRank( const LiveProgressRules& rules ) const
    {
        const int32 lastRank = static_cast<int32>( rules._listSeasonReward.size() );
        return rules._seasonPointsPerRank > 0 ? MathUtil::min( lastRank, _seasonPoints / rules._seasonPointsPerRank ) : 0;
    }

    optional<hashed_string> LiveProgress::tryClaimSeasonReward( const LiveProgressRules& rules )
    {
        if ( _seasonClaimedRank >= getSeasonRank( rules ) )
            return nullopt;
        return rules._listSeasonReward[static_cast<size_t>( _seasonClaimedRank++ )];
    }

    bool LiveProgress::hasTitle( const hashed_string& title ) const
    {
        return VectorUtil::contains( _listTitle, title );
    }
} // namespace sw
