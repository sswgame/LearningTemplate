/**
 * @file ServerDirectoryService.h
 * @brief 서버 디렉터리의 스트림 바인딩입니다. 프로토콜 표(`OnlineProtocolService`, 영역 `kServerDirectory`)로 섭니다.
 * @details 요청을 로직에 넘겨 바로 응답하고, 보이는 상태가 바뀌면 이 프로세스의 모든 클라이언트에 알리며, 버스 `sd.changed` 를 로직에 전달한다.
 *          - 상태와 목록은 로그인 전에도 쓸 수 있다(표의 `Anonymous`). 배정은 로그인한 뒤에 쓴다. 점검 허용 목록이 계정을 보기 때문이다.
 *          - 호스트에 등록하는 일은 호출하는 쪽이 한다(`host.registerServerService( &server )`, 호스트 `initialize` 전에). 버스 구독은 첫 서비스 틱에서 하며 이때는 호스트가 버스를 받은 뒤이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryProtocol.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ChannelLogic.h"

namespace sw
{
    class IAccountStatSource;
    class IGroupChannelMembership;
    class ILiveEventQuery;
    class IPartyQuery;
    class IStaffDirectory;
    class MetricRegistry;
    struct PartyQueryResult;
    class ServiceStore;
    struct OnlineCallContext;
    class OnlineServiceHost;
    class ServerDirectoryLogic;
    class ServerBus;

    /**
     * @class ServerDirectoryService
     * @brief 서버 디렉터리 바인딩입니다. 호스트 `tick` 스레드에서 씁니다.
     */
    class SW_KIT_SERVER_API ServerDirectoryService final : public OnlineProtocolService<ServerDirectoryService, ServerDirectoryProtocol>
    {
    public:
        /** @brief 채널이 쓰는 바깥입니다. 저장소 말고는 없으면 그 몫만 빠집니다. */
        struct ChannelDependencies
        {
            ServiceStore*            _pStore{ nullptr };  ///< 제재 · 운영자 지정 · 감사. 채널이 있으면 필수
            IAccountStatSource*      _pStats{ nullptr };  ///< 입장 조건. 조건 있는 채널은 이것이 없으면 아무도 못 들어온다
            IGroupChannelMembership* _pChat{ nullptr };   ///< 채널 대화방
            IPartyQuery*             _pParty{ nullptr };  ///< 파티 따라가기
            const IStaffDirectory*   _pStaff{ nullptr };  ///< 운영자 조치의 GM 대상 거절
            const ILiveEventQuery*   _pEvents{ nullptr }; ///< 채널 경험치 이벤트의 일정
            uint64                   _serverID{ 0 };
            ServerBus*               _pBus{ nullptr }; ///< 채팅 금지 뒤에 제재 변경을 알린다. 없으면 채팅은 캐시 시한이 지난 뒤에 본다(GM 제재와 같다)
        };

        ServerDirectoryService();

        /** @brief 앉은 채널의 경험치 배율이다. 채널에 없으면 100 이다. */
        int32 getExperiencePercent( AccountID accountID ) const;

        /** @brief @p pService 는 빌려 씁니다. 첫 서비스 틱 전에 지정합니다. */
        void initialize( ServerDirectoryLogic* pService, MetricRegistry& metricRegistry );
        /** @brief 배정 창이 셀 캐시를 붙입니다. 붙이지 않으면 배정이 모두 `kUnavailable` 입니다. */
        void attachCache( CacheStoreRouter& router ) { attachCallWindow( router ); }
        /** @brief 채널 설정을 받습니다. 설정이 틀리면 오류입니다. */
        [[nodiscard]] expected<void> initializeChannels( const ChannelSettings& policy, const ChannelDependencies& dependencies );
        const ChannelLogic&          getChannelLogic() const { return _channels; }
        /** @brief 창 셈을 기다리던 배정을 끝내고 버스 구독을 해제합니다. 로직은 호출하는 쪽이 종료합니다. */
        void shutdown();

        // 프로토콜 표의 메서드
        void handleCall( OnlineServerCall<ServerDirectoryGetStatusMethod> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<ServerDirectoryAssignServerMethod> call, const OnlineCallContext& context, const ServerAssignmentRequest& request );
        void handleCall( OnlineServerCall<ServerDirectoryListServersMethod> call, const OnlineCallContext& context, const ServerListRequest& request );

        void handleCall( OnlineServerCall<ServerDirectoryListChannelsMethod> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<ServerDirectoryEnterChannelMethod> call, const OnlineCallContext& context, const ChannelRequest& request );
        void handleCall( OnlineServerCall<ServerDirectoryLeaveChannelMethod> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<ServerDirectoryModerateChannelMethod> call, const OnlineCallContext& context, const ChannelModerateRequest& request );

        // IOnlineServerService
        void onAccountLeft( OnlineServiceHost& host, AccountID accountID ) override;
        void onServiceTick( OnlineServiceHost& host, UnixMilliseconds now ) override;
        void onServerBusMessage( OnlineServiceHost& host, const ServerBus& bus, const ServerBusMessage& message ) override;

    private:
        /** @brief 파티 조회 · 제재 읽기를 기다리는 입장 요청입니다. */
        struct PendingEnter
        {
            OnlineServerCall<ServerDirectoryEnterChannelMethod> _call{};
            AccountID                                           _accountID{ 0 };
            uint32                                              _number{ 0 };
            uint8                                               _bAutoAssign{ SW_FALSE };
        };

        void onPartyFound( uint64 tag, const PartyQueryResult& answer );
        /** @brief 제재를 읽고 조건을 본 뒤 앉힙니다. */
        void submitEnter( const PendingEnter& pending, vector<AccountID> listMember );
        bool isQualified( AccountID accountID, const ChannelDef& def ) const;
        void updateChannels( UnixMilliseconds now );
        /** @brief 앉은 계정의 입장 금지를 한 묶음 다시 읽습니다. 앞 묶음의 답을 기다리는 동안은 맡기지 않습니다. */
        void submitRecheck( UnixMilliseconds now );
        /** @brief 쌓인 이동을 대화방과 클라이언트에, 대기의 바뀜을 클라이언트에 알립니다. */
        void applyMoves();

    private:
        ChannelLogic                        _channels;
        ChannelDependencies                 _channelDependencies;
        unordered_map<uint64, PendingEnter> _mapTagToEnter;
        vector<ChannelMove>                 _listMoveScratch;
        vector<ChannelQueueChange>          _listQueueChangeScratch;
        uint64                              _nextTag;
        UnixMilliseconds                    _now;
        vector<string>                      _listMaintenanceScope; ///< 채널마다의 점검 범위 이름(`channel-<번호>`)이다. 설정의 채널과 같은 순서
        uint8                               _bRecheckPending;      ///< 제재 다시 읽기 한 묶음이 저장소에 있다

        ServerDirectoryLogic* _pService;
    };
} // namespace sw
