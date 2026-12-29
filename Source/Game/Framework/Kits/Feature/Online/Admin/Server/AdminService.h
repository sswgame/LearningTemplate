/**
 * @file AdminService.h
 * @brief GM 서비스(서버)입니다. GM 명령을 저장소 작업으로 맡기고 완료에서 응답합니다. 정지나 영구 정지가 걸리면 세션 끊기 인터페이스로 그 계정을 내보냅니다. 서비스 스레드 하나에서 씁니다.
 * @details - 경제 서비스와 같은 구조이다. 프로토콜 표(`OnlineProtocolService`)로 선다. 요청이 들어오는 경로는 둘이며 `handleCall` 은 로그인한 GM 연결의 요청이고 `submitCall` 은 같은 프로세스와 테스트의 요청이다. 작업 하나가 명령 하나이다.
 *          - 조회는 계정 키트의 이름 색인(`IAccountNameIndex`, 저장소)으로 이름이나 id 를 찾으므로 접속하지 않은 계정도 찾는다. 접속 여부만 이 프로세스의 계정 디렉터리로 채운다.
 *          - 세션 끊기는 새로 적용된 정지에서만 한다. 재시도로 받은 지난 결과에서는 다시 끊지 않는다.
 *          - 점검과 공지 명령은 등급만 저장소에서 확인하고 서버 디렉터리 키트(`IServerDirectoryControl`)에 넘긴다. 효과와 감사 기록은 그 키트가 쓰고, 완료는 `update` 가 회수한다.
 *          - 운영 포트는 GM 전용 호스트로 따로 두는 것을 권한다. 사설망과 TLS 를 쓴다. 첫 관리자는 서버 조립 단계가 기동할 때 `seedRole` 로 넣는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Runtime/AdminProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "Foundation/Network/Request/NetRequestClient.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IAccountDirectory;
    class IAccountNameIndex;
    class IAccountSessionControl;
    class IBalanceChangedListener;
    class ILedgerPolicy;
    class ILiveEventControl;
    class IServerDirectoryControl;
    class IUserContentModeration;
    class MetricRegistry;
    class ServerBus;
    class ServiceStore;
    struct ServiceStoreCompletion;

    /** @brief GM 서비스 설정입니다. 포인터는 빌려 씁니다. */
    struct AdminServiceDesc
    {
        const IAccountDirectory*      _pDirectory{ nullptr };           ///< 이 프로세스에 접속해 있는지에 쓴다
        const IAccountNameIndex*      _pNameIndex{ nullptr };           ///< 이름과 id 로 계정을 찾는다(저장소). 계정 키트가 없으면 null 이고 이름 조회는 UnknownAccount 이다
        IAccountSessionControl*       _pSessionControl{ nullptr };      ///< 정지나 영구 정지 뒤에 세션을 끊는다. 계정 키트가 구현한다
        ServerBus*                    _pBus{ nullptr };                 ///< 제재를 쓴 뒤 `ServiceSanctionStore::kChangedTopic` 을 낸다. 없으면 채팅은 캐시 시한이 지난 뒤에 제재를 본다
        IServerDirectoryControl*      _pDirectoryControl{ nullptr };    ///< 점검과 공지 명령을 넘긴다. 서버 디렉터리 키트가 없으면 null 이고 그 명령은 Unavailable 이다
        IBalanceChangedListener*      _pBalanceNotification{ nullptr }; ///< 지급과 회수로 바뀐 잔액을 그 계정에 알린다. 경제 키트가 없으면 null 이고 알리지 않는다
        ILiveEventControl*            _pLiveEventControl{ nullptr };    ///< 라이브 이벤트 명령을 넘긴다. 라이브 운영 키트가 없으면 null 이고 그 명령은 Unavailable 이다
        const IUserContentModeration* _pContentModeration{ nullptr };   ///< 콘텐츠 내리기에 쓴다. UserContent 키트가 없으면 null 이고 그 명령은 Unavailable 이다
        AdminRoleLimit                _roleLimit{};                     ///< 필수 — 등급마다 제재 최대 길이와 지급 최대 양(키트 설정). 없으면 `initialize` 가 거절한다
    };

    /** @brief GM 명령 하나가 응답을 기다리는 동안 드는 칸입니다. 저장소 완료 뒤 세션 끊기 · 넘기기 · 알림이 읽는다. */
    struct AdminCallRecord
    {
        UnixMilliseconds _now{ 0 };
        AdminRequest     _request{}; ///< 점검 · 공지 · 라이브 이벤트 명령만 쓴다. 등급 확인 뒤 그 키트에 넘긴다
        AccountID        _adminID{ kInvalidAccountID };
        AccountID        _targetID{ kInvalidAccountID };
        uint16           _method{ 0 };
    };

    /** @class AdminService @brief GM 명령 처리기입니다. */
    REFLECT( DevReflect )
    class SW_KIT_SERVER_API AdminService final : public OnlineProtocolService<AdminService, AdminProtocol>
    {
    public:
        REFLECT_BODY( DevReflect );
        using LocalCallTable = OnlineLocalCallTable<OnlineResult<AdminReply>>; ///< 같은 프로세스의 호출도 원격과 같은 모양(공통 범주는 `_errorCode`)으로 받는다
        using ReplyDelegate  = LocalCallTable::ReplyDelegate;

        AdminService();
        ~AdminService() override;

        AdminService( const AdminService& )            = delete;
        AdminService& operator=( const AdminService& ) = delete;

        /**
         * @brief 등급별 상한(`AdminRoleLimit`)이 없으면 false 를 반환합니다.
         * @param ledgerPolicy 지급이 볼 계정 상한이다(화폐 카탈로그, 빌려 쓴다). 참조로 받는다. 정책 없이 서면 GM 지급이 카탈로그 상한을 넘긴다.
         */
        [[nodiscard]] bool initialize( ServiceStore& store, const ILedgerPolicy& ledgerPolicy, const AdminServiceDesc& settings, MetricRegistry& metricRegistry );
        /** @brief 맡긴 작업이 끝날 때까지 저장소를 회수합니다. 상한은 5초이며 저장소를 종료하기 전에 부릅니다. */
        void shutdown();

        /** @brief 명령 하나를 처리합니다. @p adminID 는 로그인한 GM 계정이며 호스트 경로에서는 `OnlineCallContext::_accountID` 입니다. @p onReply 는 정확히 한 번 불립니다. */
        void submitCall( AccountID adminID, uint16 method, const AdminRequest& request, const NetIdempotencyKey& idempotencyKey, UnixMilliseconds now, const ReplyDelegate& onReply );
        /** @brief 서버 설정의 첫 관리자를 맡깁니다. 레코드가 없을 때만 넣으며 서버 조립 단계가 기동할 때 부릅니다. */
        void seedRole( AccountID accountID, AdminRole role, UnixMilliseconds now );

        // 프로토콜 표의 메서드 - 명령마다 요청 형식이 같아 하나로 받고 번호로 가른다(권한 표 · 저장 로직이 번호를 본다)
        template <typename TKey>
        void handleCall( OnlineServerCall<TKey> call, const OnlineCallContext& context, const AdminRequest& request )
        {
            startCall( call._callID, context._accountID, AdminProtocol::Table::getIDOf<TKey>(), request, context._idempotencyKey, context._now );
        }

        // IOnlineServerService
        /** @brief GM 리슨(서버 설정 `_adminServicePort`)이 있으면 그 연결만 받습니다 — 플레이어 포트에서는 없는 영역과 같은 답입니다. */
        OnlineServiceExposure getExposure() const override { return OnlineServiceExposure::Admin; }
        void                  onServiceTick( OnlineServiceHost& host, UnixMilliseconds now ) override;

        /** @brief 종료 드레인이 기다리는 일 수입니다 — 원격 · 같은 프로세스 호출과 저장소에 맡긴 일. */
        int32 getOpenJobCount() const { return getPendingCallCount() + _store.getOpenCount(); }

    private:
        void startCall( uint64 callID, AccountID adminID, uint16 method, const AdminRequest& request, const NetIdempotencyKey& idempotencyKey, UnixMilliseconds now );
        /** @brief 호출을 @p reply 로 끝냅니다. 같은 프로세스 호출이면 델리게이트로 `OnlineResult` 를, 호스트 호출이면 표(`finishCall` — 공통 범주 · 보존 · 지표)로 갑니다. */
        void respondCall( uint64 callID, const AdminServiceResult& serviceResult, const AdminReply& reply );
        /** @brief 등급을 확인한 점검과 공지 명령을 서버 디렉터리 키트에 넘깁니다. 넘겼으면 true 이며 완료는 `update` 가 회수한다. */
        [[nodiscard]] bool forwardDirectoryCall( uint64 callID, const AdminCallRecord& pending ) const;
        /** @brief 등급을 확인한 라이브 이벤트 명령을 라이브 운영 키트에 넘깁니다. 목록은 바로 @p inoutReply 에 채우고 false, 바꾸기는 넘기고 true 입니다. */
        [[nodiscard]] bool forwardLiveEventCall( uint64 callID, const AdminCallRecord& pending, AdminServiceResult& inoutServiceResult, AdminReply& inoutReply ) const;
        /** @brief 넘긴 키트(서버 디렉터리, 라이브 운영)의 완료를 거두어 응답하고, 거둔 수를 반환합니다. */
        int32 pollForwardedCompletions();
        /** @brief 넘긴 명령 하나를 그 결과로 끝냅니다. */
        void finishForwardedCall( uint64 callID, AdminServiceResult result );
        /** @brief 작업의 `complete` 가 호출합니다. */
        void completeCall( uint64 callID, AdminServiceResult serviceResult, AdminReply& inoutReply );
        void completeSeed( AdminServiceResult result, ServiceStoreCompletion completion );
        /** @brief 넘긴 키트의 완료를 거두고 대기 호출 수 지표를 냅니다. 서비스 틱이 부른다. */
        FUNCTION( TestCallable )
        void update();
        FUNCTION( TestCallable )
        int32 getPendingCallCount() const { return _calls.getCount() + _localCalls.getCount(); }

    private:
        LocalCallTable                         _localCalls;
        unordered_map<uint64, AdminCallRecord> _mapCallToRecord; ///< 응답을 기다리는 명령의 칸이다
        AdminServiceDesc                       _settings;
        const ILedgerPolicy*                   _pLedgerPolicy; ///< `initialize` 의 원장 정책이다. 그 전에만 null 이다
    };
} // namespace sw
