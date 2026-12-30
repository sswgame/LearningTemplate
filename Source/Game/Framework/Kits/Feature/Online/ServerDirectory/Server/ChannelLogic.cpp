#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ChannelLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IExperienceRateSource.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventQuery.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IStaffDirectory.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        struct ChannelLogicInternal
        {
            /** @brief `ChannelModeration::apply` 의 커밋 시도 하나입니다. */
            static optional<ServiceStoreResult> moderate( ServiceCommitAttempt& attempt, const IStaffDirectory* pStaff, AccountID instigatorID, const ChannelModerateRequest& request,
                                                          UnixMilliseconds now, ChannelResult& outResult )
            {
                outResult = ChannelResult::NotAllowed;
                ServiceChannelOperatorRecord instigator;
                ServiceChannelOperatorRecord target;
                uint64                       instigatorVersion = 0;
                uint64                       targetVersion     = 0;
                if ( ServiceSanctionStore::readOperator( attempt, instigatorID, instigator, instigatorVersion ) != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                if ( ServiceSanctionStore::readOperator( attempt, request._targetID, target, targetVersion ) != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                bool bStaff = false;
                if ( pStaff != nullptr && pStaff->readIsStaff( attempt, request._targetID, bStaff ) != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;

                ServiceAuditEntry audit;
                audit._instigator = ServiceAuditLog::makeAccountInstigator( instigatorID );
                audit._action     = request._action == ChannelModerateAction::Kick ? "channel.kick" : "channel.mute";
                audit._subject    = ServiceKey<kServiceChannelScopeFormat>{ static_cast<uint64>( request._number ) }.str();
                audit._memo       = request._memo;
                audit._time       = now;
                StringBuilder<constant::buffer::kMax128> after;
                after.appendFormat( "target=%# seconds=%#", request._targetID, request._lengthSeconds );
                audit._after = after.toString();

                const bool bOperator  = VectorUtil::contains( instigator._listChannel, request._number );
                const bool bProtected = VectorUtil::contains( target._listChannel, request._number ) || bStaff;
                if ( bOperator == false || bProtected )
                {
                    ServiceAuditLog::commitRejection( attempt, audit );
                    return ServiceStoreResult::Ok;
                }
                ServiceTransaction transaction;
                if ( request._action == ChannelModerateAction::Mute )
                {
                    ServiceSanctionState state;
                    if ( ServiceSanctionStore::readState( attempt, request._targetID, state ) != ServiceStoreResult::Ok )
                        return ServiceStoreResult::Unavailable;
                    const string_view      scope = audit._subject;
                    const UnixMilliseconds until = now + Duration::fromSeconds( request._lengthSeconds );
                    // 더 긴 제재(GM 이 건 것)는 운영자가 줄이지 못한다
                    if ( ServiceSanctionStore::getScopedUntil( state, ServiceScopedSanctionType::ChatMute, scope, {}, now ) > until )
                    {
                        ServiceAuditLog::commitRejection( attempt, audit );
                        return ServiceStoreResult::Ok;
                    }
                    if ( ServiceSanctionStore::setScoped( state, ServiceScopedSanctionType::ChatMute, scope, until, now ) == false )
                        return ServiceStoreResult::Unavailable;
                    ServiceSanctionStore::stageWrite( transaction, request._targetID, state );
                }
                const NetIdempotencyKey unique = NetIdempotencyKey::create();
                ServiceAuditLog::stageEntry( transaction, audit, unique.getHigh(), unique.getLow() );
                const ServiceStoreResult committed = attempt.commit( transaction );
                if ( committed == ServiceStoreResult::Conflict )
                    return nullopt;
                outResult = ChannelResult::Ok;
                return committed;
            }
        };
    } // namespace

    ServiceStoreResult ChannelModeration::apply( IServiceStoreConnection& connection, const IStaffDirectory* pStaff, AccountID instigatorID, const ChannelModerateRequest& request,
                                                 UnixMilliseconds now, ChannelResult& outResult )
    {
        return ServiceCommitRunner::run<ServiceStoreResult>( connection, "Channel.Moderate", [&]( ServiceCommitAttempt& attempt )
        { return ChannelLogicInternal::moderate( attempt, pStaff, instigatorID, request, now, outResult ); } );
    }

    ChannelResult ChannelLogic::evaluateModeration( AccountID instigatorID, const ChannelModerateRequest& request ) const
    {
        const bool bInside = getChannelOf( instigatorID ) == request._number && getChannelOf( request._targetID ) == request._number;
        if ( request._number == 0 || bInside == false )
            return ChannelResult::NotInChannel;
        const bool bMute      = request._action == ChannelModerateAction::Mute;
        const bool bLength    = request._lengthSeconds > 0 && Duration::fromSeconds( request._lengthSeconds ) <= _policy._operatorMaxMute;
        const bool bBadTarget = instigatorID == request._targetID || request._action >= ChannelModerateAction::Count;
        const bool bBadLength = bMute && bLength == false;
        return bBadTarget || bBadLength ? ChannelResult::NotAllowed : ChannelResult::Ok;
    }

    ChannelLogic::ChannelLogic()
        : _policy{}
        , _listChannel{}
        , _listMove{}
        , _listRecheck{}
        , _mapAccountToChannel{}
        , _waitingLines{}
        , _mapAccountToKick{}
        , _nextRecheck{}
        , _nextPositionReport{}
    {
    }

    expected<void> ChannelLogic::initialize( const ChannelSettings& policy )
    {
        if ( policy._listChannel.empty() )
            return {};
        const bool bLevels    = 0 < policy._busyPercent && policy._busyPercent <= policy._crowdedPercent;
        const bool bSpans     = policy._queueTimeout > Duration::zero() && policy._operatorMaxMute > Duration::zero();
        const bool bIntervals = policy._kickBanDuration > Duration::zero() && policy._sanctionRecheck > Duration::zero();
        const bool bTimes     = bSpans && bIntervals && policy._queueReportInterval > Duration::zero();
        if ( bLevels == false || bTimes == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "channel settings need 0 < _busyPercent <= _crowdedPercent and positive _queueTimeout, _queueReportInterval, _operatorMaxMute, _kickBanDuration, _sanctionRecheck" } );
        for ( const ChannelDef& def : policy._listChannel )
        {
            const bool bEventRate = def._experienceEvent.empty() || def._eventExperiencePercent > 0;
            const bool bFilled    = def._number != 0 && def._capacity > 0 && bEventRate;
            int32      sameCount{ 0 };
            for ( const ChannelDef& other : policy._listChannel )
            {
                sameCount += other._number == def._number ? 1 : 0;
            }
            if ( bFilled == false || sameCount != 1 )
                return unexpected( Error{ Error::Type::InvalidArgument, "every channel needs a unique non-zero _number, a positive _capacity, and _eventExperiencePercent with _experienceEvent" } );
        }
        _policy = policy;
        _listChannel.assign( policy._listChannel.size(), Channel{} );
        _waitingLines.reset( policy._listChannel.size() );
        return {};
    }

    int32 ChannelLogic::findIndex( uint32 number ) const
    {
        for ( size_t index = 0; index < _policy._listChannel.size(); ++index )
        {
            if ( _policy._listChannel[index]._number == number )
                return static_cast<int32>( index );
        }
        return constant::InvalidIndex::kInt32;
    }

    const ChannelDef* ChannelLogic::findDef( uint32 number ) const
    {
        const int32 index = findIndex( number );
        return index < 0 ? nullptr : &_policy._listChannel[index];
    }

    bool ChannelLogic::hasRoom( int32 index, const vector<AccountID>& listMember, uint32 number ) const
    {
        int32 addedCount = 0;
        for ( const AccountID accountID : listMember )
        {
            addedCount += getChannelOf( accountID ) == number ? 0 : 1;
        }
        return _listChannel[index]._memberCount + addedCount <= _policy._listChannel[index]._capacity;
    }

    ChannelResult ChannelLogic::enter( const vector<AccountID>& listMember, uint32 number, UnixMilliseconds now )
    {
        const int32 index = findIndex( number );
        if ( index < 0 || listMember.empty() )
            return ChannelResult::UnknownChannel;
        if ( _listChannel[index]._bClosed == SW_TRUE )
            return ChannelResult::Closed;
        // 입장 요청은 멱등이다. 이미 앉았으면 성공이고, 같은 묶음이 같은 대기열을 다시 부르면 선 자리를 지킨다.
        bool bAllSeated = true;
        for ( const AccountID accountID : listMember )
        {
            bAllSeated = bAllSeated && getChannelOf( accountID ) == number;
        }
        const size_t lineIndex     = static_cast<size_t>( index );
        const bool   bStandsInLine = bAllSeated == false && getQueuedChannel( listMember.front() ) == number &&
                                     VectorUtil::findIndexBy<&Waiting::_listMember>( _waitingLines.getGroups( lineIndex ), listMember ).has_value();
        if ( bStandsInLine )
            return ChannelResult::Queued;
        for ( const AccountID accountID : listMember )
        {
            _waitingLines.remove( accountID );
        }
        if ( bAllSeated )
            return ChannelResult::Ok;
        // 먼저 선 사람이 있으면 빈 자리가 있어도 뒤에 선다
        if ( _waitingLines.getGroups( lineIndex ).empty() && hasRoom( index, listMember, number ) )
        {
            for ( const AccountID accountID : listMember )
            {
                move( accountID, number );
            }
            return ChannelResult::Ok;
        }
        const int32 joining = static_cast<int32>( listMember.size() );
        if ( _waitingLines.getMemberCount( lineIndex ) + joining > _policy._queueCapacity || joining > _policy._listChannel[index]._capacity )
            return ChannelResult::Full;
        _waitingLines.push( lineIndex, listMember, now );
        return ChannelResult::Queued;
    }

    void ChannelLogic::move( AccountID accountID, uint32 to )
    {
        const uint32 from = getChannelOf( accountID );
        if ( from == to )
            return;
        const int32 fromIndex = findIndex( from );
        if ( fromIndex >= 0 )
            --_listChannel[fromIndex]._memberCount;
        const int32 toIndex = findIndex( to );
        if ( toIndex >= 0 )
        {
            ++_listChannel[toIndex]._memberCount;
            _mapAccountToChannel[accountID] = to;
        }
        else
        {
            _mapAccountToChannel.erase( accountID );
        }
        _listMove.push_back( ChannelMove{ accountID, from, to } );
    }

    ChannelLogic::WaitingLineTable::WaitingLineTable()
        : _listLine{}
        , _mapAccountToLine{}
        , _changeBuffer{}
    {
    }

    void ChannelLogic::WaitingLineTable::reset( size_t lineCount )
    {
        _listLine.assign( lineCount, Line{} );
        _mapAccountToLine.clear();
        _changeBuffer.clear();
    }

    void ChannelLogic::WaitingLineTable::push( size_t lineIndex, const vector<AccountID>& listMember, UnixMilliseconds since )
    {
        for ( const AccountID accountID : listMember )
        {
            remove( accountID );
            _mapAccountToLine[accountID] = lineIndex;
            _changeBuffer.push( ChannelQueueChange{ accountID, ChannelResult::Queued } );
        }
        Line& line = _listLine[lineIndex];
        line._listGroup.push_back( Waiting{ listMember, since, static_cast<int32>( line._listGroup.size() ) + 1 } );
        line._memberCount += static_cast<int32>( listMember.size() );
    }

    void ChannelLogic::WaitingLineTable::reportMovedPositions()
    {
        for ( Line& line : _listLine )
        {
            int32 position = 0;
            for ( Waiting& waiting : line._listGroup )
            {
                ++position;
                if ( waiting._reportedPosition == position )
                    continue;
                waiting._reportedPosition = position;
                for ( const AccountID accountID : waiting._listMember )
                {
                    _changeBuffer.push( ChannelQueueChange{ accountID, ChannelResult::Queued } );
                }
            }
        }
    }

    void ChannelLogic::WaitingLineTable::remove( AccountID accountID )
    {
        const auto lineIt = _mapAccountToLine.find( accountID );
        if ( lineIt == _mapAccountToLine.end() )
            return;
        Line& line = _listLine[lineIt->second];
        _mapAccountToLine.erase( lineIt );
        _changeBuffer.push( ChannelQueueChange{ accountID, ChannelResult::Ok } );
        for ( size_t groupIndex = 0; groupIndex < line._listGroup.size(); ++groupIndex )
        {
            vector<AccountID>& listMember = line._listGroup[groupIndex]._listMember;
            if ( VectorUtil::removeSingle( listMember, accountID ) == 0 )
                continue;
            --line._memberCount;
            if ( listMember.empty() )
                VectorUtil::removeAt( line._listGroup, groupIndex );
            return;
        }
    }

    void ChannelLogic::WaitingLineTable::removeFront( size_t lineIndex, size_t groupCount, ChannelResult result )
    {
        Line& line = _listLine[lineIndex];
        for ( size_t groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            const vector<AccountID>& listMember = line._listGroup[groupIndex]._listMember;
            for ( const AccountID accountID : listMember )
            {
                _mapAccountToLine.erase( accountID );
                _changeBuffer.push( ChannelQueueChange{ accountID, result } );
            }
            line._memberCount -= static_cast<int32>( listMember.size() );
        }
        line._listGroup.erase( line._listGroup.begin(), line._listGroup.begin() + static_cast<ptrdiff_t>( groupCount ) );
    }

    optional<size_t> ChannelLogic::WaitingLineTable::findLine( AccountID accountID ) const
    {
        const auto lineIt = _mapAccountToLine.find( accountID );
        return lineIt == _mapAccountToLine.end() ? nullopt : optional<size_t>{ lineIt->second };
    }

    void ChannelLogic::leave( AccountID accountID )
    {
        _waitingLines.remove( accountID );
        move( accountID, 0 );
    }

    void ChannelLogic::kick( AccountID accountID, UnixMilliseconds now )
    {
        const uint32 number = getChannelOf( accountID );
        if ( number != 0 )
            _mapAccountToKick[accountID].push_back( Kick{ now + _policy._kickBanDuration, number } );
        leave( accountID );
    }

    void ChannelLogic::setClosed( uint32 number, bool bClosed, UnixMilliseconds now )
    {
        const int32 index = findIndex( number );
        if ( index < 0 || ( _listChannel[index]._bClosed == SW_TRUE ) == bClosed )
            return;
        _listChannel[index]._bClosed = bClosed ? SW_TRUE : SW_FALSE;
        if ( bClosed == false )
            return;
        _waitingLines.removeFront( static_cast<size_t>( index ), _waitingLines.getGroups( static_cast<size_t>( index ) ).size(), ChannelResult::Closed );
        vector<AccountID> listSeated;
        for ( const auto& [accountID, channel] : _mapAccountToChannel )
        {
            if ( channel == number )
                listSeated.push_back( accountID );
        }
        for ( const AccountID accountID : listSeated )
        {
            uint32 target     = 0;
            int32  bestMember = 0;
            for ( size_t other = 0; other < _listChannel.size(); ++other )
            {
                const Channel&    channel   = _listChannel[other];
                const ChannelDef& def       = _policy._listChannel[other];
                const bool        bOpen     = channel._bClosed == SW_FALSE && channel._memberCount < def._capacity;
                const bool        bAllowed  = def._requiredStat.empty() && isKicked( accountID, def._number, now ) == false;
                const bool        bLessFull = target == 0 || channel._memberCount < bestMember;
                const bool        bUsable   = bOpen && bAllowed;
                if ( bUsable && bLessFull )
                {
                    target     = def._number;
                    bestMember = channel._memberCount;
                }
            }
            move( accountID, target );
        }
    }

    void ChannelLogic::update( UnixMilliseconds now )
    {
        for ( auto kickIt = _mapAccountToKick.begin(); kickIt != _mapAccountToKick.end(); )
        {
            VectorUtil::removeIf( kickIt->second, [now]( const Kick& kick )
            { return kick._until <= now; } );
            if ( kickIt->second.empty() )
                kickIt = _mapAccountToKick.erase( kickIt );
            else
                ++kickIt;
        }
        for ( size_t index = 0; index < _listChannel.size(); ++index )
        {
            size_t timedOutCount = 0; // 선 순서라 시한도 앞부터 지난다
            for ( const Waiting& waiting : _waitingLines.getGroups( index ) )
            {
                if ( waiting._since + _policy._queueTimeout > now )
                    break;
                ++timedOutCount;
            }
            if ( timedOutCount > 0 )
                _waitingLines.removeFront( index, timedOutCount, ChannelResult::QueueTimedOut );

            const uint32 number      = _policy._listChannel[index]._number;
            size_t       seatedCount = 0;
            for ( const Waiting& waiting : _waitingLines.getGroups( index ) )
            {
                if ( hasRoom( static_cast<int32>( index ), waiting._listMember, number ) == false )
                    break; // 앞 묶음이 못 앉으면 뒤 묶음도 기다린다
                for ( const AccountID accountID : waiting._listMember )
                {
                    move( accountID, number );
                }
                ++seatedCount;
            }
            if ( seatedCount > 0 )
                _waitingLines.removeFront( index, seatedCount, ChannelResult::Ok );
        }
        if ( ServicePeriodicJob::isPeriodDue( now, _nextPositionReport, _policy._queueReportInterval ) )
        {
            _nextPositionReport = now + _policy._queueReportInterval;
            _waitingLines.reportMovedPositions();
        }
    }

    void ChannelLogic::takeMoves( vector<ChannelMove>& outListMove )
    {
        outListMove = std::move( _listMove );
        _listMove.clear();
    }

    uint32 ChannelLogic::getChannelOf( AccountID accountID ) const
    {
        const auto channelIt = _mapAccountToChannel.find( accountID );
        return channelIt == _mapAccountToChannel.end() ? 0u : channelIt->second;
    }

    uint32 ChannelLogic::getQueuedChannel( AccountID accountID ) const
    {
        const optional<size_t> lineIndex = _waitingLines.findLine( accountID );
        return lineIndex.has_value() ? _policy._listChannel[*lineIndex]._number : 0u;
    }

    ChannelReply ChannelLogic::makeReply( AccountID accountID, ChannelResult result ) const
    {
        ChannelReply reply;
        reply._number        = getChannelOf( accountID );
        reply._channelResult = result;
        if ( const optional<size_t> lineIndex = _waitingLines.findLine( accountID ) )
        {
            const vector<Waiting>& listGroup = _waitingLines.getGroups( *lineIndex );
            int32                  position  = 1;
            while ( VectorUtil::contains( listGroup[position - 1]._listMember, accountID ) == false )
            {
                ++position;
            }
            reply._queuedNumber  = _policy._listChannel[*lineIndex]._number;
            reply._queuePosition = position;
        }
        return reply;
    }

    optional<ChannelReply> ChannelLogic::findSeat( AccountID accountID ) const
    {
        const bool bQueued = _waitingLines.findLine( accountID ).has_value();
        if ( bQueued == false && getChannelOf( accountID ) == 0 )
            return nullopt;
        return makeReply( accountID, bQueued ? ChannelResult::Queued : ChannelResult::Ok );
    }

    bool ChannelLogic::isKicked( AccountID accountID, uint32 number, UnixMilliseconds now ) const
    {
        const auto kickIt = _mapAccountToKick.find( accountID );
        if ( kickIt == _mapAccountToKick.end() )
            return false;
        for ( const Kick& kick : kickIt->second )
        {
            if ( kick._number == number && now < kick._until )
                return true;
        }
        return false;
    }

    int32 ChannelLogic::computeExperiencePercent( uint32 number, AccountID accountID, UnixMilliseconds now, const ILiveEventQuery* pEvents ) const
    {
        const ChannelDef* const pDef = findDef( number );
        if ( pDef == nullptr )
            return IExperienceRateSource::kBasePercent;
        const bool bEventOpen = pDef->_experienceEvent.empty() == false && pEvents != nullptr && pEvents->isLiveEventOpen( pDef->_experienceEvent, accountID, now );
        return bEventOpen ? pDef->_experiencePercent * pDef->_eventExperiencePercent / constant::ratio::kPercent<int32> : pDef->_experiencePercent;
    }

    bool ChannelLogic::isPlayerKillAllowed( AccountID attackerID, AccountID victimID ) const
    {
        if ( _policy._listChannel.empty() )
            return true;
        const uint32            number = getChannelOf( attackerID );
        const ChannelDef* const pDef   = findDef( number );
        return pDef != nullptr && pDef->_bPlayerKill && getChannelOf( victimID ) == number;
    }

    void ChannelLogic::takeRecheckSeats( UnixMilliseconds now, size_t maxCount, vector<Seat>& outListSeat )
    {
        outListSeat.clear();
        if ( _listRecheck.empty() && ServicePeriodicJob::isPeriodDue( now, _nextRecheck, _policy._sanctionRecheck ) )
        {
            _nextRecheck = now + _policy._sanctionRecheck;
            _listRecheck.reserve( _mapAccountToChannel.size() );
            for ( const auto& [accountID, channel] : _mapAccountToChannel )
            {
                _listRecheck.push_back( accountID );
            }
        }
        while ( _listRecheck.empty() == false && outListSeat.size() < maxCount )
        {
            const Seat seat{ _listRecheck.back(), getChannelOf( _listRecheck.back() ) };
            _listRecheck.pop_back();
            if ( seat._number != 0 ) // 줄 선 뒤에 떠난 계정은 건너뛴다
                outListSeat.push_back( seat );
        }
    }

    void ChannelLogic::leaveSeat( const Seat& seat )
    {
        if ( seat._number != 0 && getChannelOf( seat._accountID ) == seat._number )
            leave( seat._accountID );
    }

    void ChannelLogic::makeEntries( vector<ChannelEntry>& outListEntry ) const
    {
        for ( size_t index = 0; index < _listChannel.size(); ++index )
        {
            const ChannelDef& def      = _policy._listChannel[index];
            const Channel&    channel  = _listChannel[index];
            const int32       percent  = channel._memberCount * constant::ratio::kPercent<int32> / def._capacity;
            const bool        bBusy    = percent >= _policy._busyPercent;
            const bool        bCrowded = percent >= _policy._crowdedPercent;
            ChannelEntry      entry;
            entry._nameKey           = def._nameKey;
            entry._number            = def._number;
            entry._memberCount       = channel._memberCount;
            entry._capacity          = def._capacity;
            entry._experiencePercent = def._experiencePercent;
            entry._crowdLevel        = bCrowded ? ChannelCrowdLevel::Crowded : ( bBusy ? ChannelCrowdLevel::Normal : ChannelCrowdLevel::Smooth );
            entry._bOpen             = channel._bClosed == SW_TRUE ? SW_FALSE : SW_TRUE;
            entry._bPlayerKill       = def._bPlayerKill ? SW_TRUE : SW_FALSE;
            outListEntry.push_back( std::move( entry ) );
        }
    }
} // namespace sw
