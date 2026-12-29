/**
 * @file StreamConnectionTable.h
 * @brief 스트림 전송의 연결 슬롯 표입니다(슬롯 할당 · 핸들로 찾기 · 반환 · 훑기 · 통계). 플랫폼 전송(IOCP · epoll)이 같은 표 하나를 쓴다.
 * @details 슬롯은 `PagedArray`(고정 청크 표) 안에 제자리 생성되어 주소가 옮겨지지 않는다. 그래서 핸들로 찾기(`find`) · 번호로 얻기(`get`) · 훑기(`forEachSlot`)는
 *          표 잠금을 잡지 않는다. 표 잠금은 슬롯을 열고 돌려줄 때(빈 칸 목록 · 청크 발행)만 잡으므로 보내기 · 받기 · 받기 쉼 · 주소 조회 길에는 전역 잠금이 없다.
 *          세대 확인은 부르는 쪽이 그 연결의 잠금 안에서 한다(`StreamConnectionState::isLiveLocked`). 언리얼 `FChunkedFixedUObjectArray` 도 같은 이유로 고정 청크 표 위에서
 *          잠금 없이 읽는다. 담을 수 있는 슬롯 수는 `kCapacity` 이고, 넘으면 `allocate` 가 nullptr 이다(수락은 닫고 연결은 무효 핸들을 돌려준다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/unordered_map.h"

#include "Foundation/Network/Transport/StreamConnectionState.h"

namespace sw
{
    /** @brief 전송 누계 통계의 원자 계수입니다. 칸은 `StreamTransportStats` 와 같은 `StreamTransportStat` 목록이고 모두 relaxed 원자 값이다(열린 수는 표가 센다). */
    struct StreamTransportCounters
    {
        EnumArray<StreamTransportStat, atomic<uint64>> _arrTotal{};

        void add( StreamTransportStat stat, uint64 amount = 1 ) { _arrTotal[stat].fetch_add( amount, std::memory_order_relaxed ); }
        void addReceived( uint64 byteCount )
        {
            add( StreamTransportStat::ReceivedBytes, byteCount );
            add( StreamTransportStat::ReceiveCallCount );
        }
        void addSent( uint64 byteCount, uint64 callCount )
        {
            add( StreamTransportStat::SentBytes, byteCount );
            add( StreamTransportStat::SendCallCount, callCount );
        }
    };

    /**
     * @class StreamConnectionTable
     * @tparam TConnection `StreamConnectionState` 를 상속한 플랫폼 연결 형식(기본 생성할 수 있어야 한다)
     */
    template <typename TConnection>
    class StreamConnectionTable
    {
        static_assert( std::is_base_of_v<StreamConnectionState, TConnection>, "StreamConnectionTable needs a connection type derived from StreamConnectionState" );

    public:
        /** @brief 청크 하나의 슬롯 수입니다. 청크는 처음 닿을 때 만든다(연결이 적은 전송이 큰 청크를 들지 않게 작게 둔다). */
        static constexpr uint32 kSlotsPerChunk = 64;
        /** @brief 청크 표의 칸 수입니다. 표 하나가 드는 고정 크기는 칸마다 포인터 둘이다. */
        static constexpr uint32 kMaxChunkCount = 4096;

    private:
        using SlotArray = PagedArray<TConnection, PagedArrayIndexed<kSlotsPerChunk, kMaxChunkCount>>;

    public:
        /** @brief 담을 수 있는 슬롯 수입니다(64 × 4096 = 262 144). */
        static constexpr uint64 kCapacity = SlotArray::kCapacity;

        StreamConnectionTable()                                          = default;
        StreamConnectionTable( const StreamConnectionTable& )            = delete;
        StreamConnectionTable& operator=( const StreamConnectionTable& ) = delete;

        /**
         * @brief 빈 슬롯 하나를 잡아 @p openLockedFunction(TConnection&, uint32 index) 로 엽니다(표 잠금과 그 연결의 잠금 안). 열린 수를 하나 올린다.
         * @return 연 슬롯. 표가 가득 찼으면(`kCapacity`) nullptr 이고 @p outHandle 은 그대로다.
         */
        template <typename FnOpenLocked>
        TConnection* allocate( FnOpenLocked&& openLockedFunction, StreamConnectionHandle& outHandle )
        {
            ScopedLock<mutex> lock{ _mutex };
            return allocateLocked( openLockedFunction, outHandle );
        }

        /**
         * @brief 받은 연결의 슬롯을 엽니다(`allocate` 와 같다). 연결 상한(`_maxConnections`) · 주소당 상한(`_maxConnectionsPerRemote`)을 넘거나 표가 가득 찼으면 열지 않고
         *        nullptr 이다(부르는 쪽이 소켓을 닫는다). 받지 않은 수락은 까닭대로 여기서 센다(`RejectedAtCapacityCount` · `RejectedPerRemoteCount`).
         * @details 연결 상한도 표 잠금 안에서 본다 — I/O 스레드 여럿이 함께 수락해도 넘지 않는다. `_bBehindProxy` 면 지금 주소는 프록시라 세지 않는다.
         *          위 층이 `rebindRemote` 로 원래 주소를 알려 줄 때 센다.
         */
        template <typename FnOpenLocked>
        TConnection* allocateAccepted( const NetAddress& remote, const StreamTransportDesc& settings, FnOpenLocked&& openLockedFunction, StreamConnectionHandle& outHandle )
        {
            const bool        bCounted = settings._maxConnectionsPerRemote > 0 && settings._bBehindProxy == SW_FALSE;
            const uint64      limitKey = bCounted ? remote.makeLimitKey() : 0;
            ScopedLock<mutex> lock{ _mutex };
            if ( _openCount.load( std::memory_order_relaxed ) >= settings._maxConnections )
            {
                _counters.add( StreamTransportStat::RejectedAtCapacityCount );
                return nullptr;
            }
            if ( bCounted && isRemoteFullLocked( limitKey, settings._maxConnectionsPerRemote ) )
            {
                _counters.add( StreamTransportStat::RejectedPerRemoteCount );
                return nullptr;
            }
            TConnection* pConnection = allocateLocked( openLockedFunction, outHandle );
            if ( pConnection == nullptr )
            {
                _counters.add( StreamTransportStat::RejectedAtCapacityCount ); // 슬롯 표(`kCapacity`)가 가득 찼다
                return nullptr;
            }
            if ( bCounted )
            {
                ScopedLock<mutex> connectionLock{ pConnection->getMutex() };
                pConnection->setLimitKeyLocked( limitKey );
                ++_mapRemoteCount[limitKey];
            }
            return pConnection;
        }

        /**
         * @brief 받은 연결의 원래 주소를 @p remote 로 바꾸고 그 주소로 다시 셉니다. 주소당 상한을 넘거나 살아 있는 연결이 아니면 false 이고 세지 않는다(부르는 쪽이 닫는다).
         * @param maxConnectionsPerRemote 0 이면 세지 않고 주소만 바꾼다.
         */
        [[nodiscard]] bool rebindRemote( StreamConnectionHandle handle, const NetAddress& remote, int32 maxConnectionsPerRemote )
        {
            TConnection* const pConnection = find( handle );
            if ( pConnection == nullptr )
                return false;
            TConnection&      connection = *pConnection;
            ScopedLock<mutex> lock{ _mutex };
            ScopedLock<mutex> connectionLock{ connection.getMutex() };
            if ( connection.isLiveLocked( handle ) == false )
                return false;
            decrementRemoteLocked( connection );
            const uint64 limitKey = maxConnectionsPerRemote > 0 ? remote.makeLimitKey() : 0;
            if ( limitKey != 0 && isRemoteFullLocked( limitKey, maxConnectionsPerRemote ) )
            {
                _counters.add( StreamTransportStat::RejectedPerRemoteCount ); // 부르는 쪽이 닫는다 — 위 층은 이 연결을 열린 것으로 보지 않는다
                return false;
            }
            if ( limitKey != 0 )
                ++_mapRemoteCount[limitKey];
            connection.setLimitKeyLocked( limitKey );
            connection.setRemoteLocked( remote );
            return true;
        }

        /** @brief 살아 있는 @p handle 의 시작 교환(TLS · 프록시 첫머리)이 끝났음을 그 연결의 잠금 안에서 적습니다. 없는 슬롯이면 아무것도 하지 않는다. */
        void markHandshakeComplete( StreamConnectionHandle handle )
        {
            visitConnection( handle, [handle]( TConnection& connection ) SW_REQUIRES_LOCK( connection.getMutex() )
            { connection.markHandshakeCompleteLocked( handle ); } );
        }

        /** @brief 살아 있는 @p handle 의 상대 주소입니다(그 연결의 잠금 안에서 읽는다). 없는 슬롯 · 지난 세대면 빈 주소다. */
        NetAddress findRemote( StreamConnectionHandle handle ) const
        {
            NetAddress remote{};
            visitConnection( handle, [handle, &remote]( TConnection& connection ) SW_REQUIRES_LOCK( connection.getMutex() )
            { remote = connection.findRemoteLocked( handle ); } );
            return remote;
        }

        /** @brief 핸들의 슬롯입니다. 잠금을 잡지 않는다. 무효 · 범위 밖 · 아직 없는 칸이면 nullptr 이다. 세대는 부르는 쪽이 연결 잠금 안에서 본다. */
        TConnection* find( StreamConnectionHandle handle ) const
        {
            if ( handle.isValid() == false )
                return nullptr;
            return _listSlot.find( handle.index() );
        }

        /** @brief 번호 @p index 의 슬롯입니다(이 표가 내준 번호여야 한다 — 입출력 통지에 실린 번호). 잠금을 잡지 않는다. */
        TConnection& get( uint32 index ) const
        {
            TConnection* pConnection = _listSlot.find( index );
            SW_ASSERT( pConnection != nullptr );
            return *pConnection;
        }

        /**
         * @brief 닫힘을 알린 슬롯을 돌려줍니다. 그 연결의 잠금 안에서 @p freeLockedFunction(TConnection&) 로 비운 뒤 빈 칸 목록에 넣는다.
         * @details 표 잠금을 먼저 잡는다(`allocate` 와 같은 순서). 비우기 전에 빈 칸 목록에 넣으면 다른 스레드가 아직 닫는 중인 슬롯을 연다.
         */
        template <typename FnFreeLocked>
        void release( TConnection& connection, uint32 index, FnFreeLocked&& freeLockedFunction )
        {
            ScopedLock<mutex> lock{ _mutex };
            {
                ScopedLock<mutex> connectionLock{ connection.getMutex() };
                decrementRemoteLocked( connection );
                freeLockedFunction( connection );
            }
            _freeSlot.push( index );
            _openCount.fetch_sub( 1, std::memory_order_relaxed );
            _counters.add( StreamTransportStat::ClosedCount );
        }

        /**
         * @brief 만든 슬롯마다(빈 슬롯 포함) @p fn(TConnection&, uint32 index) 를 부릅니다. 잠금을 잡지도, 목록을 복사하지도 않는다.
         * @details 훑는 사이 열리고 닫히는 슬롯이 있으므로 @p fn 은 그 연결의 잠금 안에서 상태를 다시 본다. 훑기를 시작한 뒤 새로 만든 칸은 다음 훑기가 본다.
         */
        template <typename Fn>
        void forEachSlot( Fn&& fn ) const
        {
            const uint32 slotCount = _slotCount.load( std::memory_order_acquire );
            for ( uint32 index = 0; index < slotCount; ++index )
            {
                fn( *_listSlot.find( index ), index );
            }
        }

        int32 getOpenCount() const { return _openCount.load( std::memory_order_acquire ); }

        StreamTransportCounters& getCounters() { return _counters; }

        /** @brief 누계 통계입니다. */
        StreamTransportStats getStats() const
        {
            StreamTransportStats stats;
            for ( const StreamTransportStat stat : EnumRange<StreamTransportStat>{} )
            {
                stats._arrTotal[stat] = _counters._arrTotal[stat].load( std::memory_order_relaxed );
            }
            stats._openCount = _openCount.load( std::memory_order_relaxed );
            return stats;
        }

    private:
        /** @brief @p handle 의 슬롯이 있으면 그 연결의 잠금 안에서 @p fn(TConnection&) 을 부릅니다. 세대는 @p fn 이 `…Locked( handle )` 로 본다. */
        template <typename Fn>
        void visitConnection( StreamConnectionHandle handle, Fn&& fn ) const
        {
            TConnection* const pConnection = find( handle );
            if ( pConnection == nullptr )
                return;
            ScopedLock<mutex> lock{ pConnection->getMutex() };
            fn( *pConnection );
        }

        template <typename FnOpenLocked>
        TConnection* allocateLocked( FnOpenLocked& openLockedFunction, StreamConnectionHandle& outHandle ) SW_REQUIRES_LOCK( _mutex )
        {
            uint32 index = 0;
            if ( _freeSlot.tryPop( index ) == false )
            {
                index = _slotCount.load( std::memory_order_relaxed );
                if ( _listSlot.getOrCreate( index ) == nullptr )
                    return nullptr;
                _slotCount.store( index + 1, std::memory_order_release ); // 청크를 발행한 뒤에 늘린다. 잠금 없이 훑는 쪽은 늘어난 수까지 청크를 본다
            }
            TConnection&      connection = *_listSlot.find( index );
            ScopedLock<mutex> connectionLock{ connection.getMutex() };
            openLockedFunction( connection, index );
            _openCount.fetch_add( 1, std::memory_order_relaxed );
            outHandle = connection.makeHandle( index );
            return &connection;
        }

        bool isRemoteFullLocked( uint64 limitKey, int32 maxConnectionsPerRemote ) const SW_REQUIRES_LOCK( _mutex )
        {
            const auto found = _mapRemoteCount.find( limitKey );
            return found != _mapRemoteCount.end() && found->second >= maxConnectionsPerRemote;
        }

        /** @brief 연결이 센 주소 수를 되돌립니다(표 잠금 · 연결 잠금 안). */
        void decrementRemoteLocked( TConnection& connection ) SW_REQUIRES_LOCK( _mutex, connection.getMutex() )
        {
            const uint64 limitKey = connection.getLimitKeyLocked();
            if ( limitKey == 0 )
                return;
            connection.setLimitKeyLocked( 0 );
            const auto found = _mapRemoteCount.find( limitKey );
            if ( found != _mapRemoteCount.end() && --found->second <= 0 )
                _mapRemoteCount.erase( found );
        }

    private:
        mutable SlotArray                              _listSlot{};               ///< 찾기는 잠금 없이, 청크 발행(`getOrCreate`)은 `_mutex` 아래에서
        mutex                                          _mutex{};                  ///< 빈 칸 목록과 청크 발행만 지킨다(패킷 길은 잡지 않는다)
        IDAllocator<uint32, IDPolicy::Reuse> _freeSlot SW_GUARDED_BY( _mutex ){}; ///< `_mutex` 아래
        unordered_map<uint64, int32> _mapRemoteCount   SW_GUARDED_BY( _mutex ){}; ///< 주소 키(`NetAddress::makeLimitKey`) → 센 연결 수. `_mutex` 아래
        atomic<uint32>                                 _slotCount{ 0 };           ///< 만든 슬롯 수(청크 발행 뒤 release 로 늘린다)
        atomic<int32>                                  _openCount{ 0 };
        StreamTransportCounters                        _counters{};
    };
} // namespace sw
