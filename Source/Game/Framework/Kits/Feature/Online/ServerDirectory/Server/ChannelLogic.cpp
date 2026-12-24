#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ChannelLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"

namespace sw
{
    namespace
    {
        struct ChannelLogicInternal
        {
            static constexpr int32 kPercentScale  = 100;
            static constexpr int64 kMinutesPerDay = 24 * 60;
        };
    } // namespace

    ChannelLogic::ChannelLogic()
        : _policy{}
        , _listChannel{}
        , _listWaiting{}
        , _listMove{}
        , _mapAccountToChannel{}
        , _mapAccountToKick{}
    {
    }

    expected<void> ChannelLogic::initialize( const ChannelPolicy& policy )
    {
        if ( policy._listChannel.empty() )
            return {};
        const bool bLevels    = 0 < policy._busyPercent && policy._busyPercent <= policy._crowdedPercent;
        const bool bSpans     = policy._queueTimeout > Duration::zero() && policy._operatorMaxMute > Duration::zero();
        const bool bIntervals = policy._kickBanDuration > Duration::zero() && policy._sanctionRecheck > Duration::zero();
        const bool bTimes     = bSpans && bIntervals;
        if ( bLevels == false || bTimes == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "channel settings need 0 < _busyPercent <= _crowdedPercent and positive _queueTimeout, _operatorMaxMute, _kickBanDuration, _sanctionRecheck" } );
        for ( const ChannelDef& def : policy._listChannel )
        {
            const bool bFilled = def._number != 0 && def._capacity > 0;
            int32      sameCount{ 0 };
            for ( const ChannelDef& other : policy._listChannel )
            {
                sameCount += other._number == def._number ? 1 : 0;
            }
            if ( bFilled == false || sameCount != 1 )
                return unexpected( Error{ ErrorKind::InvalidArgument, "every channel needs a unique non-zero _number and a positive _capacity" } );
        }
        _policy = policy;
        _listChannel.assign( policy._listChannel.size(), Channel{} );
        return {};
    }

    int32 ChannelLogic::findIndex( uint32 number ) const
    {
        for ( size_t index = 0; index < _policy._listChannel.size(); ++index )
        {
            if ( _policy._listChannel[index]._number == number )
                return static_cast<int32>( index );
        }
        return constant::invalid_index::kInt32;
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

    ChannelResult ChannelLogic::enter( const vector<AccountID>& listMember, uint32 number, UnixMilliseconds now, int32& outQueuePosition )
    {
        outQueuePosition  = 0;
        const int32 index = findIndex( number );
        if ( index < 0 || listMember.empty() )
            return ChannelResult::UnknownChannel;
        if ( _listChannel[index]._bClosed == SW_TRUE )
            return ChannelResult::Closed;
        for ( const AccountID accountID : listMember )
        {
            dropWaiting( accountID );
        }
        int32 waitingCount = 0;
        int32 groupCount   = 0;
        for ( const Waiting& waiting : _listWaiting )
        {
            if ( waiting._number != number )
                continue;
            waitingCount += static_cast<int32>( waiting._listMember.size() );
            ++groupCount;
        }
        // 먼저 선 사람이 있으면 빈 자리가 있어도 뒤에 선다
        if ( groupCount == 0 && hasRoom( index, listMember, number ) )
        {
            for ( const AccountID accountID : listMember )
            {
                move( accountID, number );
            }
            return ChannelResult::Ok;
        }
        const int32 joining = static_cast<int32>( listMember.size() );
        if ( waitingCount + joining > _policy._queueCapacity || joining > _policy._listChannel[index]._capacity )
            return ChannelResult::Full;
        _listWaiting.push_back( Waiting{ listMember, now, number } );
        outQueuePosition = groupCount + 1;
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

    void ChannelLogic::dropWaiting( AccountID accountID )
    {
        for ( Waiting& waiting : _listWaiting )
        {
            VectorUtil::removeValue( waiting._listMember, accountID );
        }
        VectorUtil::removeIf( _listWaiting, []( const Waiting& waiting )
        { return waiting._listMember.empty(); } );
    }

    void ChannelLogic::leave( AccountID accountID )
    {
        dropWaiting( accountID );
        move( accountID, 0 );
    }

    void ChannelLogic::kick( AccountID accountID, UnixMilliseconds now )
    {
        const uint32 number = getChannelOf( accountID );
        if ( number != 0 )
            _mapAccountToKick[accountID] = Kick{ now + _policy._kickBanDuration, number };
        leave( accountID );
    }

    void ChannelLogic::setClosed( uint32 number, bool bClosed )
    {
        const int32 index = findIndex( number );
        if ( index < 0 || ( _listChannel[index]._bClosed == SW_TRUE ) == bClosed )
            return;
        _listChannel[index]._bClosed = bClosed ? SW_TRUE : SW_FALSE;
        if ( bClosed == false )
            return;
        VectorUtil::removeIf( _listWaiting, [number]( const Waiting& waiting )
        { return waiting._number == number; } );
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
                const Channel& channel   = _listChannel[other];
                const bool     bOpen     = channel._bClosed == SW_FALSE && channel._memberCount < _policy._listChannel[other]._capacity;
                const bool     bLessFull = target == 0 || channel._memberCount < bestMember;
                if ( bOpen && bLessFull )
                {
                    target     = _policy._listChannel[other]._number;
                    bestMember = channel._memberCount;
                }
            }
            move( accountID, target );
        }
    }

    void ChannelLogic::update( UnixMilliseconds now )
    {
        VectorUtil::removeIf( _listWaiting, [this, now]( const Waiting& waiting )
        { return waiting._since + _policy._queueTimeout <= now; } );
        vector<uint32> listBlocked; // 앞 묶음이 못 앉은 채널은 뒤 묶음도 기다린다
        for ( size_t position = 0; position < _listWaiting.size(); )
        {
            const Waiting seated  = _listWaiting[position];
            const int32   index   = findIndex( seated._number );
            const bool    bBefore = VectorUtil::contains( listBlocked, seated._number );
            if ( bBefore || hasRoom( index, seated._listMember, seated._number ) == false )
            {
                listBlocked.push_back( seated._number );
                ++position;
                continue;
            }
            _listWaiting.erase( _listWaiting.begin() + static_cast<ptrdiff_t>( position ) );
            for ( const AccountID accountID : seated._listMember )
            {
                move( accountID, seated._number );
            }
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

    int32 ChannelLogic::getMemberCount( uint32 number ) const
    {
        const int32 index = findIndex( number );
        return index < 0 ? 0 : _listChannel[index]._memberCount;
    }

    uint32 ChannelLogic::getQueuedChannel( AccountID accountID ) const
    {
        for ( const Waiting& waiting : _listWaiting )
        {
            if ( VectorUtil::contains( waiting._listMember, accountID ) )
                return waiting._number;
        }
        return 0;
    }

    bool ChannelLogic::isKicked( AccountID accountID, uint32 number, UnixMilliseconds now ) const
    {
        const auto kickIt = _mapAccountToKick.find( accountID );
        if ( kickIt == _mapAccountToKick.end() )
            return false;
        return kickIt->second._number == number && now < kickIt->second._until;
    }

    void ChannelLogic::getSeatedAccounts( vector<AccountID>& outListAccount ) const
    {
        for ( const auto& [accountID, channel] : _mapAccountToChannel )
        {
            outListAccount.push_back( accountID );
        }
    }

    void ChannelLogic::makeEntries( UnixMilliseconds now, vector<ChannelEntry>& outListEntry ) const
    {
        constexpr int64 kMinutesPerDay = ChannelLogicInternal::kMinutesPerDay;
        const int64     minute         = now.count() / ( constant::time::kMillisecondsPerSecond * constant::time::kSecondsPerMinute ) % kMinutesPerDay;
        for ( size_t index = 0; index < _listChannel.size(); ++index )
        {
            const ChannelDef& def      = _policy._listChannel[index];
            const Channel&    channel  = _listChannel[index];
            const int32       percent  = channel._memberCount * ChannelLogicInternal::kPercentScale / def._capacity;
            const bool        bBusy    = percent >= _policy._busyPercent;
            const bool        bCrowded = percent >= _policy._crowdedPercent;
            ChannelEntry      entry;
            entry._nameKey            = def._nameKey;
            entry._number             = def._number;
            entry._memberCount        = channel._memberCount;
            entry._capacity           = def._capacity;
            entry._experiencePercent  = def._experiencePercent;
            entry._level              = static_cast<uint8>( ( bBusy ? 1 : 0 ) + ( bCrowded ? 1 : 0 ) );
            entry._bAllowPlayerAttack = def._bAllowPlayerAttack;
            entry._bOpen              = channel._bClosed == SW_TRUE ? SW_FALSE : SW_TRUE;
            for ( const ChannelEventDef& event : def._listEvent )
            {
                if ( ( minute - event._startMinute + kMinutesPerDay ) % kMinutesPerDay < event._lengthMinutes )
                    entry._activeEventID = event._eventID;
            }
            outListEntry.push_back( std::move( entry ) );
        }
    }
} // namespace sw
