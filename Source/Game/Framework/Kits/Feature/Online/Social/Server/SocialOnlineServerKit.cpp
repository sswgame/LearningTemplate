#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IBalanceChangedListener.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IExperienceRateSource.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IGroupChannelMembership.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/GuildLogic.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialLogic.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialService.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionHook.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

// 친구 키트의 서버 조립 — 친구 · 길드 서비스와 바인딩을 만들고, 차단 목록을 기반 인터페이스(`IAccountBlockList`)로 문맥에 내놓는다(채팅이 차단을 지킨다).
// 설정은 `SocialKitConfig` 이다.
// 접속 상태는 계정 키트가, 이름 찾기는 계정 키트의 이름 인덱스가 준다(없으면 이름으로 신청하기가 NotFound 로 끝난다).
// 길드 창고의 이전 가능 여부와 꺼낼 때의 화폐 상한은 경제 키트가 문맥에 내놓은 원장 정책을 쓴다(필수 의존).
// 채팅 키트가 있으면 길드 이벤트(가입, 떠남, 접속한 멤버 붙이기)로 길드 채널 멤버를 바꾼다. 접속한 계정의 길드는 바인딩이 로그인 때 붙인다.
// 다른 서버에 있는 계정이 내보내지면 그 서버의 채널에는 다음 접속까지 남는다(이벤트는 처리한 서버에서만 난다).

namespace sw
{
    namespace
    {
        /** @brief 친구 서비스의 차단 목록을 기반 인터페이스로 내놓습니다. */
        class SocialBlockList final : public IAccountBlockList
        {
        public:
            explicit SocialBlockList( const SocialLogic* pService )
                : _pService{ pService }
            {
            }

            AccountBlockState  getBlockState( AccountID ownerID, AccountID otherID ) const override { return _pService->queryBlockLocal( ownerID, otherID ); }
            ServiceStoreResult readBlockState( IServiceStoreConnection& connection, AccountID ownerID, AccountID otherID, AccountBlockState& outState ) const override
            {
                return SocialLogic::readBlockState( connection, ownerID, otherID, outState );
            }

        private:
            const SocialLogic* _pService;
        };

        /**
         * @brief 친구 키트의 탈퇴 정리입니다 — 관계(`SocialLogic::deleteAccount`) 뒤 길드(`GuildLogic::deleteAccount`)를 지웁니다.
         * @details 짝을 지운 상대는 다 못 끝낸 회차에서도 친구 로직에 넘긴다. 접속해 있는 상대의 메모리 관계 목록이 다음 틱에 다시 읽혀 지운 계정이 빠진다.
         */
        class SocialAccountDeletionHook final : public IAccountDeletionHook
        {
        public:
            explicit SocialAccountDeletionHook( const SocialLogic* pSocialLogic )
                : _pSocialLogic{ pSocialLogic }
            {
            }

            [[nodiscard]] ServiceStoreResult onAccountDeleted( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) const override
            {
                vector<AccountID>        listCounterpart;
                const ServiceStoreResult links = SocialLogic::deleteAccount( connection, accountID, now, &listCounterpart );
                _pSocialLogic->queueDeletedLinks( accountID, listCounterpart );
                return links == ServiceStoreResult::Ok ? GuildLogic::deleteAccount( connection, accountID, now ) : links;
            }
            [[nodiscard]] uint32 getVersion() const override { return IAccountDeletionHook::kFirstVersion; }

        private:
            const SocialLogic* _pSocialLogic; ///< 키트가 소유하며 탈퇴 정리보다 오래 산다
        };

        /**
         * @class SocialOnlineServerKit
         * @brief 친구 키트의 서버 조립입니다.
         */
        // 원장 정책은 필수다 — 길드 창고가 이전 불가 자산을 가르는 기준이라 경제 키트 없이 서면 유료 재화가 공용 창고로 간다.
        class SocialOnlineServerKit final : public OnlineServerKit<OnlineKitRequired<const ILedgerPolicy>, OnlineKitOptional<const IAccountNameIndex, AccountPresence, IBalanceChangedListener>, OnlineKitUnordered<IGroupChannelMembership, const IExperienceRateSource>>
        {
        public:
            SocialOnlineServerKit()
                : _socialLogic{}
                , _guildLogic{}
                , _socialService{}
                , _blocks{ &_socialLogic }
                , _accountDeletionHook{ &_socialLogic }
                , _linkPolicy{}
                , _guildSettings{}
                , _pGroupChannels{ nullptr }
                , _pHost{ nullptr }
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                SocialKitConfig kitConfig;
                expected<void>  result = entry.readSettings( kitConfig );
                if ( result.has_value() == false )
                    return result;
                // 관계 줄 전부가 목록 응답 하나에 담겨야 한다 — 넘는 설정으로 서면 목록이 잘려 클라이언트가 관계를 잃는다.
                if ( kitConfig._links.isWithinWireLimits() == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the social kit setting _links adds up to more than one link page can carry (SocialLimit::kMaxLinkPage)" } );
                _linkPolicy             = kitConfig._links;
                _guildSettings          = kitConfig._guild;
                expected<void> activity = _guildSettings._activity.validate();
                if ( activity.has_value() == false )
                {
                    Error error = activity.error();
                    return unexpected( error.prependDetail( "_guild._activity: " ) );
                }
                expected<void> table = _guildLogic.setLevelTable( kitConfig._listGuildLevelExperience );
                if ( table.has_value() == false )
                {
                    Error error = table.error();
                    return unexpected( error.prependDetail( "_listGuildLevelExperience: " ) );
                }
                return registerServerService( context, entry, &_socialService )
                    .and_then( [&]
                { return exposeInterface<IAccountBlockList>( context, entry, _blocks ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, GuildLogic::makeInviteTTLRule( kitConfig._expiredInviteTTL.getExpireAfter() ), kitConfig._expiredInviteTTL ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, GuildLogic::makeApplicationTTLRule( kitConfig._expiredApplicationTTL.getExpireAfter() ), kitConfig._expiredApplicationTTL ); } )
                    .and_then( [&]
                { return ServiceIdempotency::addTTLRule( context, entry ); } );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& unordered ) override
            {
                SocialLogic::Dependencies dependencies;
                dependencies._pStore     = context._pStore;
                dependencies._pRouter    = context._pRouter;
                dependencies._pBus       = context._pBus;
                dependencies._pNameIndex = interfaces.find<const IAccountNameIndex>();
                dependencies._linkPolicy = _linkPolicy;
                _socialLogic.initialize( dependencies );
                _guildLogic.initialize( context._pStore, _guildSettings, interfaces.get<const ILedgerPolicy>(), dependencies._pNameIndex );
                // 채팅 키트는 순서 없는 목록(`OnlineKitUnordered`)에 적는다 — 채팅이 이 키트의 차단 목록에 의존해 순환이 된다. 채팅의 멤버 창은 채팅 서비스가 서기 전과 내린 뒤의 호출을 무시하므로
                // 순서가 없어도 되고, 찾기는 모든 키트의 `initialize` 뒤인 여기서 한다.
                _pGroupChannels = unordered.find<IGroupChannelMembership>();
                if ( _pGroupChannels != nullptr )
                    _guildEventSubscription = _guildLogic.registerEventDelegate( SW_DELEGATE_METHOD( GuildLogic::EventDelegate, &SocialOnlineServerKit::onGuildEvent, this ) );
                _socialService.initialize( &_socialLogic, &_guildLogic, interfaces.find<AccountPresence>(), context._metricRegistry );
                _socialService.setExperienceRate( unordered.find<const IExperienceRateSource>() );
                _socialService.setBalanceNotification( interfaces.find<IBalanceChangedListener>() ); // 경제 키트(길드 창고 · 납품의 잔액 변경 알림)
                // 다른 키트의 초대 알림(파티 초대)도 받는 계정의 차단을 지키게 호스트에 건다. 알림을 낸 키트는 받는 계정의 관계를 모르므로 받는 계정이 붙은 서버가 거른다.
                _pHost = context._pHost;
                if ( _pHost != nullptr )
                    _pHost->setBlockList( &_blocks );
                return {};
            }

            /** @brief 탈퇴한 계정의 관계 · 길드 레코드를 지운다(`SocialAccountDeletionHook`). */
            const IAccountDeletionHook* getAccountDeletionHook() const override { return &_accountDeletionHook; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 저장소에 맡긴 친구 · 길드 요청. */
            int32 getOpenJobCount() const override { return _socialLogic.getPendingCount() + _guildLogic.getPendingCount(); }

            void stop() override
            {
                if ( _pHost != nullptr )
                    _pHost->setBlockList( nullptr ); // 호스트를 내리기 전이다. 그 뒤로 이 키트의 목록을 보지 않는다
                _pHost = nullptr;
                if ( isStarted() )
                    _socialService.shutdown();
            }

            void shutdown() override
            {
                // 친구 · 길드 로직은 저장소 일을 회수한 뒤(호스트와 저장소를 종료한 뒤) 종료한다 — 서비스 계약.
                _guildEventSubscription.reset();
                if ( isStarted() == false )
                    return;
                _guildLogic.shutdown();
                _socialLogic.shutdown();
            }

        private:
            /** @brief 길드 이벤트를 길드 채널 멤버로 옮깁니다. */
            void onGuildEvent( const GuildLogic::Event& event )
            {
                if ( event._type == GuildLogic::Event::Type::Left )
                {
                    _pGroupChannels->removeGroupMember( GroupChannelType::Guild, event._guildID, event._accountID );
                    return;
                }
                _pGroupChannels->addGroupMember( GroupChannelType::Guild, event._guildID, event._accountID, event._now );
            }

        private:
            SocialLogic               _socialLogic;
            GuildLogic                _guildLogic;
            SocialService             _socialService;
            SocialBlockList           _blocks;
            SocialAccountDeletionHook _accountDeletionHook;
            SocialLinkSettings        _linkPolicy;             ///< 관계 수 상한(`initialize` 가 설정에서 읽어 `start` 가 서비스에 넘긴다)
            GuildSettings             _guildSettings;          ///< 길드 운영 값(같다)
            IGroupChannelMembership*  _pGroupChannels;         ///< 채팅 키트가 없으면 null 이고 길드 이벤트를 받지 않는다
            OnlineServiceHost*        _pHost;                  ///< 차단 목록을 건 호스트(`start` 가 걸고 `stop` 이 뗀다)
            Subscription              _guildEventSubscription; ///< 길드 이벤트 칸 구독(`start` 가 걸고 `shutdown` 이 놓는다)
        };
    } // namespace

    SW_GAME_REGISTER_ONLINE_SERVER_KIT( SocialOnlineServerKit, OnlineServerKitName::kSocial );
} // namespace sw
