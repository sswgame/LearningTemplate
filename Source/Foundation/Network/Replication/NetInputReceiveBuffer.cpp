#include "pch.h"

#include "Foundation/Network/Replication/NetInputReceiveBuffer.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 보내는 창과 받는 버퍼가 같은 규칙으로 입력 한 칸을 검사하고 채웁니다. */
        struct NetInputReceiveBufferInternal
        {
            /** @brief 형식이 받는 크기이고, 크기가 있으면 바이트도 있는지입니다. */
            static bool isValidData( const NetInputFormat& format, const uint8* pData, int32 byteCount )
            {
                return format.isValidEntrySize( byteCount ) && ( byteCount == 0 || pData != nullptr );
            }

            /** @brief 고리의 @p tick 칸을 잡아 바이트와 틱을 넣습니다. */
            static void fillEntry( KeyedRingBuffer<NetInputEntry>& inoutList, uint32 tick, const uint8* pData, int32 byteCount )
            {
                NetInputEntry& entry = inoutList.claim( tick );
                if ( byteCount > 0 )
                    entry._bytes.assign( pData, pData + byteCount );
                else
                    entry._bytes.clear();
                entry._tick = tick;
            }
        };
    } // namespace

    NetInputSendWindow::NetInputSendWindow()
        : _entryList{}
        , _format{}
        , _oldestTick{ 0 }
        , _latestTick{ 0 }
        , _firstUnacknowledgedTick{ 0 }
        , _bHasEntry{ SW_FALSE }
    {
    }

    void NetInputSendWindow::initialize( int32 capacity, const NetInputFormat& format )
    {
        _format = format;
        _entryList.initialize( MathUtil::max( 1, capacity ) );
        reset();
    }

    void NetInputSendWindow::reset()
    {
        _entryList.reset();
        _oldestTick              = 0;
        _latestTick              = 0;
        _firstUnacknowledgedTick = 0;
        _bHasEntry               = SW_FALSE;
    }

    bool NetInputSendWindow::tryAppend( uint32 tick, const uint8* pData, int32 byteCount )
    {
        const bool bValidData        = NetInputReceiveBufferInternal::isValidData( _format, pData, byteCount );
        const bool bCannotStoreInput = _entryList.getCapacity() == 0 || bValidData == false || tick == KeyedRingBuffer<NetInputEntry>::kEmpty;
        if ( bCannotStoreInput )
            return false;
        if ( _bHasEntry == SW_TRUE && tick == _latestTick )
            return false; // 이미 있다 — 처음 값이 남는다
        if ( _bHasEntry == SW_TRUE && tick < _latestTick )
            reset(); // 틱이 줄었다 — 새 판이다. 옛 확인은 이 판의 것이 아니다
        if ( _bHasEntry == SW_FALSE || tick != _latestTick + 1u )
            _oldestTick = tick; // 처음이거나 틱이 건너뛰었다 — 그 앞과 이어 실을 수 없다
        NetInputReceiveBufferInternal::fillEntry( _entryList, tick, pData, byteCount );
        _latestTick = tick;
        _bHasEntry  = SW_TRUE;
        // 고리 한 바퀴보다 오래된 것은 덮였다 — 그만큼 확인이 없으면 가장 오래된 것부터 잊는다.
        const uint32 capacity = static_cast<uint32>( _entryList.getCapacity() );
        if ( tick - _oldestTick >= capacity )
            _oldestTick = tick - capacity + 1u;
        return true;
    }

    void NetInputSendWindow::acknowledge( uint32 firstMissingTick )
    {
        if ( _bHasEntry == SW_FALSE )
            return; // 넣은 것이 없다 — 지난 판의 확인일 수 있다
        // 아직 넣지 않은 틱은 확인할 수 없고, 확인은 늘기만 한다(비신뢰라 늦게 온 옛 확인이 있다).
        const uint32 clamped     = MathUtil::min( firstMissingTick, _latestTick + 1u );
        _firstUnacknowledgedTick = MathUtil::max( _firstUnacknowledgedTick, clamped );
    }

    uint32 NetInputSendWindow::getFirstPendingTick() const
    {
        return _bHasEntry == SW_TRUE ? MathUtil::max( _firstUnacknowledgedTick, _oldestTick ) : _firstUnacknowledgedTick;
    }

    int32 NetInputSendWindow::getPendingCount() const
    {
        const uint32 first = getFirstPendingTick();
        return _bHasEntry == SW_TRUE && first <= _latestTick ? static_cast<int32>( _latestTick - first + 1u ) : 0;
    }

    const NetInputEntry& NetInputSendWindow::getEntry( uint32 tick ) const
    {
        const NetInputEntry* pEntry = _entryList.find( tick );
        if ( pEntry == nullptr ) // [_oldestTick, _latestTick] 는 이어 넣었고 고리 크기를 넘지 않는다 — 늘 들어 있다
            ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
        return *pEntry;
    }

    NetInputReceiveBuffer::NetInputReceiveBuffer()
        : _entryList{}
        , _format{}
        , _windowFirst{ 0 }
        , _windowEnd{ 0 }
        , _firstMissingTick{ 0 }
        , _mode{ NetInputWindowMode::Manual }
    {
    }

    void NetInputReceiveBuffer::initialize( int32 capacity, const NetInputFormat& format, NetInputWindowMode mode )
    {
        _format = format;
        _mode   = mode;
        _entryList.initialize( MathUtil::max( 1, capacity ) );
        reset();
    }

    void NetInputReceiveBuffer::reset()
    {
        _entryList.reset();
        _windowFirst      = 0;
        _windowEnd        = static_cast<uint32>( _entryList.getCapacity() );
        _firstMissingTick = 0;
    }

    void NetInputReceiveBuffer::setWindow( uint32 first, uint32 end )
    {
        _windowFirst       = MathUtil::max( _windowFirst, first );
        const uint64 limit = MathUtil::min( static_cast<uint64>( _windowFirst ) + static_cast<uint64>( _entryList.getCapacity() ), static_cast<uint64>( kNoWindowEnd ) );
        _windowEnd         = static_cast<uint32>( MathUtil::clamp( static_cast<uint64>( end ), static_cast<uint64>( _windowFirst ), limit ) );
        advanceFirstMissingTick();
    }

    bool NetInputReceiveBuffer::store( uint32 tick, const uint8* pData, int32 byteCount )
    {
        if ( NetInputReceiveBufferInternal::isValidData( _format, pData, byteCount ) == false )
            return false;
        if ( _mode == NetInputWindowMode::FollowNewest )
            followTick( tick );
        if ( canStore( tick ) == false )
            return false;
        NetInputReceiveBufferInternal::fillEntry( _entryList, tick, pData, byteCount );
        advanceFirstMissingTick();
        return true;
    }

    const NetInputEntry* NetInputReceiveBuffer::find( uint32 tick ) const
    {
        return _entryList.find( tick );
    }

    const NetInputEntry* NetInputReceiveBuffer::findLatestAtOrBefore( uint32 tick, uint32 lowestTick ) const
    {
        if ( _entryList.getCapacity() == 0 || tick < lowestTick )
            return nullptr;
        // 링 한 바퀴보다 앞은 슬롯이 겹친다 — 거기까지만 본다.
        const uint32 stepCount = MathUtil::min( tick - lowestTick, static_cast<uint32>( _entryList.getCapacity() ) - 1u ) + 1u;
        for ( uint32 step = 0; step < stepCount; ++step )
        {
            const NetInputEntry* pEntry = find( tick - step );
            if ( pEntry != nullptr )
                return pEntry;
        }
        return nullptr;
    }

    optional<uint32> NetInputReceiveBuffer::findOldestTick() const
    {
        if ( _entryList.hasNewest() == false )
            return nullopt;
        const uint32 newestTick = _entryList.getNewest();
        for ( uint32 tick = MathUtil::max( _windowFirst, _entryList.computeOldest() ); tick <= newestTick; ++tick )
        {
            if ( _entryList.find( tick ) != nullptr )
                return tick;
        }
        return nullopt;
    }

    bool NetInputReceiveBuffer::canStore( uint32 tick ) const
    {
        const bool bInWindow      = _windowFirst <= tick && tick < _windowEnd;
        const bool bTickNotNeeded = _entryList.getCapacity() == 0 || bInWindow == false || tick < _firstMissingTick;
        if ( bTickNotNeeded )
            return false;
        return find( tick ) == nullptr; // 이미 있다(다시 보낸 것)
    }

    void NetInputReceiveBuffer::followTick( uint32 tick )
    {
        // 받은 가장 새 틱이 창 끝에 오게 — 고리 크기보다 오래된 것은 놓는다.
        const uint64 next     = static_cast<uint64>( tick ) + 1u;
        const uint64 capacity = static_cast<uint64>( _entryList.getCapacity() );
        if ( capacity == 0 )
            return;
        setWindow( static_cast<uint32>( next > capacity ? next - capacity : 0u ), kNoWindowEnd );
    }

    void NetInputReceiveBuffer::advanceFirstMissingTick()
    {
        // 창 아래는 더 받지 않는다 — 받은 것으로 친다.
        _firstMissingTick = MathUtil::max( _firstMissingTick, _windowFirst );
        while ( _firstMissingTick != kNoWindowEnd && find( _firstMissingTick ) != nullptr )
        {
            ++_firstMissingTick;
        }
    }
} // namespace sw
