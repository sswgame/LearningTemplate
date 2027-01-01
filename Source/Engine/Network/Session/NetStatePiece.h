/**
 * @file NetStatePiece.h
 * @brief 콘텐츠와 함께 커지는 상태를 신뢰 순서 메시지 여러 개로 나눠 보내고 모으는 공용 부품입니다. 판 상태 · 자리 상태 · 레코드 · 파괴 스냅숏 · 하우징 부지 · 롤백의 확정 상태가 함께 씁니다.
 * @details 보내는 쪽은 상태마다 상한을 두지 않는다 — 조각 크기는 `NetStateDelta::getMaxStateBytes`, 나눈 상태 전체의 방어 상한은 `NetStateDelta::getMaxSplitStateBytes`(둘 다 서버 설정 `_netLimit`)다.
 *          신뢰 창은 `NetSendMode::failOnFull` 의 몫만 쓰고, 차면 다음 `flush` 가 같은 조각부터 잇는다 — 큰 상태가 연결을 닫거나 다른 신뢰 메시지를 굶기지 않는다(언리얼 `FNetBlobSplitter` 의 자리).
 * @code
 *     (void)_sendQueue.tryPush( connectionID, key, pBytes );                           // 보내는 쪽 — 아직 나가지 않은 같은 열쇠의 옛 상태는 새것이 대신한다
 *     _sendQueue.flush( [this]( int32 connectionID, uint64 key, NetStatePiece&& piece ) { return sendPiece( ... ); } );
 *     if ( _assembly.tryAppend( body._piece ) == false ) return NetHandleResult::Malformed; // 받는 쪽
 *     if ( _assembly.tryTake( bytes ) ) apply( bytes );
 * @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Network/Session/NetStateDelta.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <utility>

namespace sw
{
    /** @brief 나눠 보내는 상태의 조각 하나입니다. 메시지 본문으로 그대로 쓰거나 본문의 칸으로 둡니다. */
    REFLECT()
    struct SW_API NetStatePiece
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _stateBytes{ 0 }; ///< 나누기 전 상태 전체의 바이트 수
        PROPERTY()
        uint32 _offset{ 0 }; ///< 이 조각이 시작하는 자리. 0 이면 새 상태의 시작이다
        PROPERTY( MaxCount = NetStateDelta::kMaxWireStateBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{};

        /** @brief 상태 @p state 의 @p offset 에서 시작하는 조각입니다. 길이는 `NetStateDelta::getMaxStateBytes` 까지입니다(빈 상태는 빈 조각 하나다). */
        static NetStatePiece make( const vector<uint8>& state, uint32 offset );

        /** @brief 이 조각 하나가 상태 전체이면 true 입니다. */
        bool isWhole() const { return _offset == 0 && _bytes.size() == _stateBytes; }
    };

    /**
     * @class NetStateAssembly
     * @brief 받는 쪽 — 순서대로 온 조각을 이어 상태 하나로 모읍니다.
     * @details 적힌 전체 크기를 믿고 미리 잡지 않는다 — 메모리는 실제로 받은 바이트만큼만 는다.
     */
    class SW_API NetStateAssembly
    {
    public:
        NetStateAssembly();

        /** @brief 조각 하나를 잇습니다. 앞 조각과 이어지지 않거나, 전체 크기를 넘거나, 전체가 `NetStateDelta::getMaxSplitStateBytes` 를 넘으면 모으던 것을 버리고 false 입니다(깨진 메시지다). */
        [[nodiscard]] bool tryAppend( const NetStatePiece& piece );
        /** @brief 상태를 다 모았으면 @p outBytes 에 옮기고 비운 뒤 true 입니다. */
        [[nodiscard]] bool tryTake( vector<uint8>& outBytes );
        void               reset();

    private:
        vector<uint8> _bytes;
        uint32        _stateBytes;
        uint8         _bStarted; ///< 첫 조각을 받았고 아직 꺼내지 않았다
    };

    /**
     * @class NetStateSendQueue
     * @brief 보내는 쪽 — 연결마다 아직 다 나가지 않은 상태의 줄입니다. 같은 상태를 여러 연결에 보내면 바이트를 함께 듭니다.
     * @details 한 연결 안에서는 넣은 차례대로 한 상태씩 끝까지 보낸다. 보내기 시작한 상태는 끝까지 가고, 시작하지 않은 상태는 같은 열쇠의 새 상태가 그 자리를 대신하므로 줄이 열쇠 수보다 길게 밀리지 않는다.
     */
    class SW_API NetStateSendQueue
    {
    public:
        /** @brief 연결 @p connectionID 에 보낼 열쇠 @p key 의 상태를 줄에 넣습니다. `NetStateDelta::getMaxSplitStateBytes` 를 넘으면 오류를 남기고 넣지 않으며 false 입니다(받는 쪽이 깨진 메시지로 보고 끊는다). */
        [[nodiscard]] bool tryPush( int32 connectionID, uint64 key, shared_ptr<const vector<uint8>> pBytes );
        /** @brief 떠난 연결의 줄을 버립니다. */
        void remove( int32 connectionID );
        void clear() { _listEntry.clear(); }
        /** @brief 연결 @p connectionID 에 다 보내지 못한 상태가 있으면 true 입니다. */
        bool isPending( int32 connectionID ) const;
        /** @brief 연결 @p connectionID 에 열쇠 @p key 의 다 보내지 못한 상태가 있으면 true 입니다. */
        bool isPending( int32 connectionID, uint64 key ) const;

        /**
         * @brief 보낼 수 있는 만큼 조각을 보냅니다. 프레임마다, 그리고 넣은 바로 뒤에 부릅니다.
         * @param send `bool( int32 connectionID, uint64 key, NetStatePiece&& piece )`. 신뢰 창이 차 넣지 못했으면 false 이고, 그 연결은 다음 `flush` 가 같은 조각부터 잇는다.
         */
        template <typename TSend>
        void flush( const TSend& send )
        {
            vector<int32> listBlocked;
            for ( Entry& entry : _listEntry )
            {
                while ( entry._bDone == SW_FALSE && isBlocked( listBlocked, entry._connectionID ) == false )
                {
                    NetStatePiece piece      = NetStatePiece::make( *entry._pBytes, entry._offset );
                    const uint32  pieceBytes = static_cast<uint32>( piece._bytes.size() );
                    if ( send( entry._connectionID, entry._key, std::move( piece ) ) )
                        advance( entry, pieceBytes );
                    else
                        listBlocked.push_back( entry._connectionID );
                }
            }
            removeDone();
        }

    private:
        struct Entry
        {
            shared_ptr<const vector<uint8>> _pBytes{};
            uint64                          _key{ 0 };
            int32                           _connectionID{ 0 };
            uint32                          _offset{ 0 }; ///< 다음에 보낼 자리. 0 이면 아직 시작하지 않았다
            uint8                           _bDone{ SW_FALSE };
        };

        static bool isBlocked( const vector<int32>& listBlocked, int32 connectionID );
        static void advance( Entry& inoutEntry, uint32 pieceBytes );
        void        removeDone();

    private:
        vector<Entry> _listEntry{};
    };
} // namespace sw
