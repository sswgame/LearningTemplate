/**
 * @file SanctionConnectAdmission.h
 * @brief 게임 포트의 제재 정책입니다. 정지 · 영구 정지 · 이 서버 입장 금지가 걸린 계정의 게임 연결을 바로 끊고, 미리 받아 둔 접속 티켓으로 다시 들어오는 것을 거절합니다.
 * @details - 로그인 서버의 세션 끊기(`IAccountSessionControl`)는 서비스 연결만 닫는다. 게임 포트는 티켓만 보므로(`AccountConnectAuthenticator`) 제재 버스(`ServiceSanctionStore::kChangedTopic`)를
 *            직접 듣고, 본문은 계정 id 뿐이라 제재 레코드를 저장소에서 읽어 정한다 — 버스 글만 믿고 끊지 않는다.
 *          - 로그인이 새 티켓을 막고 이미 나간 티켓은 시한(`LoginSettings::_ticketLifetime`)이 짧으므로, 기동 전에 걸린 제재는 읽지 않는다.
 *          - 정지된 계정을 게임에서 내보내는 것은 언리얼 `AGameSession::KickPlayer` · 밴 목록(`PreLogin` 거절)을 함께 쓰는 것과 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IConnectAdmission.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

namespace sw
{
    class INetPeers;

    /**
     * @class SanctionConnectAdmission
     * @brief 제재가 걸린 계정을 내보내고 받지 않는 정책입니다. `evaluateAdmission` 외에는 서버 루프 스레드 하나에서 씁니다.
     */
    class SW_KIT_SERVER_API SanctionConnectAdmission final : public IConnectAdmission
    {
    public:
        SanctionConnectAdmission();
        ~SanctionConnectAdmission() override;

        SanctionConnectAdmission( const SanctionConnectAdmission& )            = delete;
        SanctionConnectAdmission& operator=( const SanctionConnectAdmission& ) = delete;

        /** @brief 제재 버스를 듣기 시작합니다. 셋 다 빌려 쓰므로 그보다 먼저 `stop` 해야 합니다. @p serverID 는 입장 금지의 서버 범위(`kServiceServerScopeFormat`)를 만듭니다. */
        void start( OnlineServiceHost& host, ServiceStore& store, INetPeers& peers, uint64 serverID, UnixMilliseconds now );
        /** @brief 버스 구독을 놓고 맡긴 읽기를 거둡니다. 접속 인증기를 뗀 뒤에 부릅니다. */
        void stop();
        /** @brief 시각을 넣고 끝난 제재를 지웁니다. */
        void update( UnixMilliseconds now );

        /** @brief 제재가 걸린 것을 들은 계정이면 거절합니다. 접속 인증기가 네트워크 스레드에서 부릅니다. */
        NetAuthenticationResult evaluateAdmission( AccountID accountID ) const override;

    private:
        /** @brief 제재 버스의 메시지를 정책에 넘기는 멤버입니다. */
        class BusListener final : public IServerBusListener
        {
        public:
            explicit BusListener( SanctionConnectAdmission& admission );

            void onServerBusMessage( OnlineServiceHost& host, const ServerBus& bus, const ServerBusMessage& message ) override;

        private:
            SanctionConnectAdmission& _admission;
        };

        /** @brief @p accountID 의 제재가 바뀌었습니다. 저장소에서 다시 읽고 걸린 것이 있으면 막습니다. */
        void readSanction( AccountID accountID );
        /** @brief @p accountID 의 로그인을 막는 제재가 @p blockedUntil 까지입니다(기준점이면 없음). 걸렸으면 그 계정의 연결을 모두 끊습니다. */
        void applyBlock( AccountID accountID, UnixMilliseconds blockedUntil );
        void disconnectAccount( AccountID accountID );

    private:
        mutable mutex                                                        _mutex;                  ///< 막은 계정 목록을 지킨다(인증기는 네트워크 스레드). 쥔 채 `INetPeers` 를 부르지 않는다 — 인증기는 엔드포인트 잠금을 쥐고 온다
        unordered_map<AccountID, UnixMilliseconds> _mapAccountToBlockedUntil SW_GUARDED_BY( _mutex ); ///< 막은 계정과 제재의 끝 시각이다
        unordered_map<AccountID, uint64>                                     _mapAccountToReadCount;  ///< 읽는 중인 계정과 마지막 읽기 번호다. 앞선 읽기가 늦게 끝나도 새 값을 덮지 않는다
        ServiceStoreTracker                                                  _store;
        string                                                               _serverScope;
        BusListener                                                          _busListener;
        Subscription                                                         _subscription;
        INetPeers*                                                           _pPeers;
        uint64                                                               _readCount; ///< 시작한 읽기 수다
        UnixMilliseconds                                                     _now;
    };
} // namespace sw
