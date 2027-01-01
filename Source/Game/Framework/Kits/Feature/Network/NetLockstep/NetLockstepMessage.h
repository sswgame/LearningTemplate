/**
 * @file NetLockstepMessage.h
 * @brief 락스텝 키트(락스텝 · 롤백 세션)의 메시지 표입니다. 두 세션이 한 영역을 나눠 받으므로 표를 따로 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Container/vector.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/Network/Session/NetStatePiece.h"

#include "Game/Framework/Kits/Feature/Network/NetKitMessageRange.h"
#include "Game/Framework/Runtime/Base/Network/NetMatchLink.h"

#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class INetMessageHandler;
    class INetPeers;

    /** @brief 틱 하나의 입력(양쪽 — 서버가 받아 다른 클라이언트에 그대로 나눈다) 본문입니다. 필드 순서가 와이어 형식이다. */
    REFLECT()
    struct LockstepInputBody
    {
        REFLECT_BODY();

        static constexpr int32 kMaxInputBytes = 1000; ///< 틱 하나의 입력 상한. 종류, 플레이어, 틱, 길이와 함께 메시지 하나(1024 B)에 들어간다. 넘는 입력은 예약하지 않는다

        PROPERTY()
        uint32 _matchID{ 0 }; ///< 판 번호(`LockstepDesc::_matchID`) — 다르면 지난 판의 늦은 메시지다
        PROPERTY( Min = 0 )
        int32 _player{ 0 };
        PROPERTY()
        uint32 _tick{ 0 };
        PROPERTY( MaxCount = LockstepInputBody::kMaxInputBytes, Min = 0, Max = 255 )
        vector<uint8> _input{};
    };

    /** @brief 틱 하나의 상태 체크섬 본문입니다. */
    REFLECT()
    struct LockstepChecksumBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _matchID{ 0 }; ///< 판 번호(`LockstepDesc::_matchID`) — 다르면 지난 판의 늦은 메시지다
        PROPERTY( Min = 0 )
        int32 _player{ 0 };
        PROPERTY()
        uint32 _tick{ 0 };
        PROPERTY()
        uint32 _checksum{ 0 };
    };

    /** @brief 이탈 알림(서버 → 모두) 본문입니다. 그 플레이어가 빈 입력이 되는 틱이다. */
    REFLECT()
    struct LockstepLeaveBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _matchID{ 0 }; ///< 판 번호(`LockstepDesc::_matchID`) — 다르면 지난 판의 늦은 메시지다
        PROPERTY( Min = 0 )
        int32 _player{ 0 };
        PROPERTY()
        uint32 _tick{ 0 };
    };

    /** @brief 보낸 쪽이 플레이어 하나에 대해 아는 것입니다(확인과 프레임 이점). */
    REFLECT()
    struct RollbackPeerBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _firstMissingFrame{ 0 }; ///< 그 플레이어의 입력을 빈틈없이 받은 다음 프레임
        PROPERTY()
        int32 _localAdvantage{ 0 }; ///< 그 플레이어보다 앞선 프레임 수. 받는 쪽이 창 안인지 본다
    };

    /** @brief 롤백 입력 묶음(양쪽 — 서버가 다른 클라이언트에 그대로 나눈다) 본문입니다. 프레임 하나의 입력은 1 바이트다. */
    REFLECT()
    struct RollbackInputBody
    {
        REFLECT_BODY();

        static constexpr int32 kFrameWindow = 64; ///< 메시지 하나에 싣는 입력 프레임 수(받는 창의 반)
        static constexpr int32 kMaxPlayers  = 16; ///< 한 판의 플레이어 수. 메시지마다 플레이어별 확인을 싣는다

        PROPERTY()
        uint32 _matchID{ 0 }; ///< 판 번호(`RollbackDesc::_matchID`) — 다르면 지난 판의 늦은 메시지다
        PROPERTY( Min = 0 )
        int32 _player{ 0 };
        PROPERTY( Min = 0 )
        int32 _frame{ 0 }; ///< 보낸 쪽의 지금 프레임
        PROPERTY()
        uint32 _firstInputFrame{ 0 };
        PROPERTY( MaxCount = RollbackInputBody::kMaxPlayers )
        vector<RollbackPeerBody> _listPeer{}; ///< 플레이어 순서. 수는 판의 플레이어 수와 같다
        PROPERTY( MaxCount = RollbackInputBody::kFrameWindow, Min = 0, Max = 255 )
        vector<uint8> _listInput{}; ///< 첫 프레임부터 하나씩
    };

    /**
     * @brief 서버의 확정 프레임 상태 하나입니다. 통째로 `LayoutSerializer` 바이트로 만들어 나눠 보냅니다(`RollbackStateBody`).
     * @details 지난번에 보낸 상태와 크기가 같으면 그 상태에서 바뀐 것만 싣는다.
     */
    REFLECT()
    struct RollbackHostStateBody
    {
        REFLECT_BODY();

        static constexpr int32 kMaxGroupCount = NetLimitSettings::kMaxSplitStateLimit / NetStateDelta::kGroupBytes; ///< 나눠 보낼 수 있는 가장 큰 상태의 묶음 수

        PROPERTY( Min = 0 )
        int32 _frame{ 0 };
        PROPERTY( MaxCount = RollbackHostStateBody::kMaxGroupCount )
        DynamicBitset _changedGroup{}; ///< 비었으면 `_state` 가 상태 전체다. 아니면 지난 상태에서 바뀐 묶음이고 `_state` 는 `NetStateDelta::_bytes` 와 같은 꼴이다
        PROPERTY( MaxCount = NetLimitSettings::kMaxSplitStateLimit, Min = 0, Max = 255 )
        vector<uint8> _state{};
    };

    /** @brief 서버의 확정 프레임 상태(서버 → 모두)의 조각 하나입니다. */
    REFLECT()
    struct RollbackStateBody
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _matchID{ 0 }; ///< 판 번호(`RollbackDesc::_matchID`) — 다르면 지난 판의 늦은 메시지다
        PROPERTY()
        NetStatePiece _piece{}; ///< `RollbackHostStateBody` 바이트의 조각
    };

    /** @brief 락스텝 키트의 메시지 표입니다. 종류 · 마스크 · 와이어 버전은 표에서 나온다(`NetMessageTable`). */
    struct NetLockstepMessage
    {
        using Table = NetMessageTable<NetKitMessageRange::kLockstep,
                                      NetHandledMessageDesc<NetLimitedMessageDesc<NetMessageBodyDesc<struct NetLockstepInputMessage, 0, NetMessageDirection::Both, NetChannelType::ReliableOrdered, LockstepInputBody>, NetRequestLimit::kBurst>, class LockstepSession>,
                                      NetHandledMessageDesc<NetLimitedMessageDesc<NetMessageBodyDesc<struct NetLockstepChecksumMessage, 1, NetMessageDirection::Both, NetChannelType::ReliableOrdered, LockstepChecksumBody>, NetRequestLimit::kBurst>, class LockstepSession>,
                                      NetHandledMessageDesc<NetLimitedMessageDesc<NetMessageBodyDesc<struct NetLockstepRollbackInputMessage, 2, NetMessageDirection::Both, NetChannelType::Unreliable, RollbackInputBody>, NetRequestLimit::kBurst>, class RollbackSession>,
                                      // 서버 → 모두
                                      NetHandledMessageDesc<NetMessageBodyDesc<struct NetLockstepLeaveMessage, 3, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, LockstepLeaveBody>, class LockstepSession>,
                                      NetHandledMessageDesc<NetMessageBodyDesc<struct NetLockstepRollbackStateMessage, 4, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, RollbackStateBody>, class RollbackSession>>;

        static constexpr int32 kMaxInputBytes = LockstepInputBody::kMaxInputBytes; ///< 값은 `LockstepInputBody` 한 곳(본문 형식의 MaxCount 와 같은 값)

        // 플레이어 번호 규칙은 락스텝 · 롤백 세션이 함께 쓴다: 서버가 플레이어 0, 연결 n 이 플레이어 n + 1 이다.
        /** @brief 플레이어 수가 1 이상이고 내 번호가 그 안이면 true 입니다. 두 세션의 시작 검사입니다. */
        static constexpr bool isValidPlayerSetup( int32 playerCount, int32 localPlayer ) { return playerCount >= 1 && 0 <= localPlayer && localPlayer < playerCount; }
        /** @brief 연결 @p connectionID 가 맡은 플레이어 번호입니다. */
        static constexpr int32 getConnectionPlayer( int32 connectionID ) { return connectionID + 1; }
        /** @brief 플레이어 @p player(서버 0 번이 아닌 것)의 연결입니다(`getConnectionPlayer` 의 반대). */
        static constexpr int32 getPlayerConnection( int32 player ) { return player - 1; }
        /** @brief 서버(@p bServer)가 받은 메시지의 플레이어 번호가 보낸 연결의 번호가 아니면 true 입니다(남의 입력 위조). 클라이언트는 서버가 나눈 메시지를 받으므로 보지 않습니다. */
        static constexpr bool isSpoofedPlayer( bool bServer, int32 connectionID, int32 player ) { return bServer && player != getConnectionPlayer( connectionID ); }
    };

    /**
     * @class NetLockstepDuelLink
     * @brief 2 인 대전의 넷 세션 연결입니다 — 처리기 구독, 맡은 플레이어, 상대가 판의 월드(씬)에 있는지. 락스텝 · 롤백 세션을 쓰는 쪽이 함께 씁니다.
     * @details 서버(리슨 호스트)가 0 번, 붙는 클라이언트가 1 번입니다. 판 번호는 서버 월드의 세대입니다 — 판마다 씬을 다시 열므로 두 쪽이 함께 아는 값이고,
     *          같은 연결의 재대결에서 지난 판의 늦은 입력이 거절됩니다. 구독은 처리기의 주소를 들므로 링크는 처리기(세션) 뒤에 선언합니다.
     */
    class SW_KIT_API NetLockstepDuelLink
    {
    public:
        /**
         * @brief 앞 연결을 닫고, 넷 세션이 열려 있으면 @p handler 를 답니다. 넷 세션이 없으면 혼자 하는 판이라 `isAttached` 가 false 인 채 true 입니다.
         * @return 처리기를 달지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool attach( INetMessageHandler& handler );
        void               close();

        bool isAttached() const { return _link.isAttached(); }
        /** @brief 맡은 플레이어입니다(혼자 하면 0). 놓은(`closeIfPeerLost`) 뒤에도 `close` 할 때까지 같습니다. */
        int32 getLocalPlayer() const { return _localPlayer; }
        /** @brief 붙은 동안만 부릅니다. */
        INetPeers& getPeers() const { return _link.getPeers(); }
        /** @brief 붙은 동안만 부릅니다. */
        uint32 getWorldGeneration() const { return _link.getWorldGeneration(); }
        /** @brief 상대가 판 @p matchID 의 월드에 들어와 있으면 true 입니다. 붙기만 하고 씬을 읽는 상대에게 낸 입력은 받을 처리기가 없어 사라집니다. */
        [[nodiscard]] bool isPeerInWorld( uint32 matchID ) const;

        /**
         * @brief 판 도중에 세션을 놓아야 하면(넷 세션이 닫혔다 · 들어왔던 상대가 나갔다 · 세션 결함 @p bFault) @p closeOwner 를 부르고 true 입니다(한 번).
         * @details @p closeOwner 는 이 링크를 닫는 주인의 `close` 입니다. 맡은 플레이어는 그대로 둡니다.
         */
        template <typename FN>
        [[nodiscard]] bool closeIfPeerLost( uint32 matchID, bool bFault, const FN& closeOwner )
        {
            if ( _link.isOpen() == false || updatePeerLost( matchID, bFault ) == false )
                return false;
            const int32 localPlayer = _localPlayer;
            closeOwner();
            _localPlayer = localPlayer;
            return true;
        }

    private:
        /** @brief 상대가 들어왔는지 적고, 놓아야 하면 true 입니다. */
        [[nodiscard]] bool updatePeerLost( uint32 matchID, bool bFault );

    private:
        NetMatchLink _link{};
        int32        _localPlayer{ 0 };
        bool         _bPeerJoined{ false }; ///< 상대가 판의 월드에 들어온 적이 있다
    };
} // namespace sw
