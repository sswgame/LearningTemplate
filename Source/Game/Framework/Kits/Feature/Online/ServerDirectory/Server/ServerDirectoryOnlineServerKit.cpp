#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Time/Deadline.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IAccountStatSource.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IExperienceRateSource.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IGroupChannelMembership.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventQuery.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IPartyQuery.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IStaffDirectory.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/IChannelRules.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryLogic.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryService.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "sw/config/ScriptReadMembers/ServerDirectoryKitConfig.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

// 서버 디렉터리 키트의 서버 조립 — 점검 · 공지 · 접속 서버 배정 서비스와 바인딩을 만든다.
// 이 서버를 디렉터리에 등록하는 일(하트비트)은 키트가 아니라 런타임이 온라인 설정의 `_publicAddress` 로 한다.
// 설정은 `ServerDirectoryKitConfig` 이다.

namespace sw
{
    namespace
    {
        /** @brief 채널 배율을 경험치를 주는 키트에 내놓는 창입니다. */
        class ChannelExperienceRateSource final : public IExperienceRateSource
        {
        public:
            explicit ChannelExperienceRateSource( const ServerDirectoryService* pServer )
                : _pServer{ pServer }
            {
            }

            int32 getExperiencePercent( AccountID accountID ) const override { return _pServer->getExperiencePercent( accountID ); }

        private:
            const ServerDirectoryService* _pServer;
        };

        /** @brief 채널 규칙을 게임 서버에 내놓는 창입니다. */
        class ChannelRules final : public IChannelRules
        {
        public:
            explicit ChannelRules( const ServerDirectoryService* pServer )
                : _pServer{ pServer }
            {
            }

            bool isPlayerKillAllowed( AccountID attackerID, AccountID victimID ) const override { return _pServer->getChannelLogic().isPlayerKillAllowed( attackerID, victimID ); }

        private:
            const ServerDirectoryService* _pServer;
        };

        /**
         * @class ServerDirectoryOnlineServerKit
         * @brief 서버 디렉터리 키트의 서버 조립입니다.
         */
        // 채널이 쓰는 바깥은 순서 없는 의존이다 — GM 키트가 이 키트의 점검 창을 순서 있는 의존으로 받아 순환이 된다
        class ServerDirectoryOnlineServerKit final
            : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<>, OnlineKitUnordered<IAccountStatSource, IGroupChannelMembership, IPartyQuery, const IStaffDirectory, const ILiveEventQuery>>
        {
        public:
            ServerDirectoryOnlineServerKit()
                : _logic{}
                , _service{}
                , _experienceRate{ &_service }
                , _channelRules{ &_service }
                , _settings{}
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                expected<void> result = entry.readSettings<ServerDirectoryKitConfig>( _settings );
                if ( result.has_value() == false )
                    return result;
                // 점검 · 공지 창은 GM 키트가 `start` 에서 읽는다(GM 키트의 선택 의존). 점검 받아들이기 정책은 같은 서버의 `gameConnect` 가 게임 포트에 건다.
                const ServiceTTLConfig& announcementTTL = _settings._endedAnnouncementTTL;
                return registerServerService( context, entry, &_service )
                    .and_then( [&]
                { return exposeInterface<IServerDirectoryControl>( context, entry, _logic ); } )
                    .and_then( [&]
                { return exposeInterface<IExperienceRateSource>( context, entry, _experienceRate ); } )
                    .and_then( [&]
                { return exposeInterface<IChannelRules>( context, entry, _channelRules ); } )
                    .and_then( [&]
                { return exposeInterface<IConnectAdmission>( context, entry, _logic.getConnectAdmission() ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, ServerDirectoryLogic::makeAnnouncementTTLRule( announcementTTL.getExpireAfter() ), announcementTTL ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, ServerDirectoryLogic::makeMaintenanceTTLRule( announcementTTL.getExpireAfter() ), announcementTTL ); } );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& unordered ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the server directory needs a cache" } );
                ServerDirectoryLogic::Dependencies dependencies;
                dependencies._pStore          = context._pStore;
                dependencies._pRouter         = context._pRouter;
                dependencies._pBus            = context._pBus;
                _settings._seatReservationTTL = context._pConfig->_seatReservation;
                _settings._connectType        = context._serverDescriptor._type;
                _logic.initialize( dependencies, _settings );
                // 게임 포트의 점검 정책은 표를 읽은 뒤에만 선다. 못 읽으면 모르는 채로 받거나 모두 거절하는 서버가 되므로 기동을 멈춘다(폴백 없음)
                if ( _logic.loadNow( context._now, Deadline::after( ClockReference::realTime(), ServiceStore::kStopDrain ) ) == false )
                {
                    _logic.shutdown();
                    return unexpected( Error{ Error::Type::ExternalFailure, "the server directory could not read its maintenance and notice tables at startup" } );
                }
                _service.initialize( &_logic, context._metricRegistry );
                _service.attachCache( *context._pRouter );
                ServerDirectoryService::ChannelDependencies channel;
                channel._pStore         = context._pStore;
                channel._pStats         = unordered.find<IAccountStatSource>();
                channel._pChat          = unordered.find<IGroupChannelMembership>();
                channel._pParty         = unordered.find<IPartyQuery>();
                channel._pStaff         = unordered.find<const IStaffDirectory>();
                channel._pEvents        = unordered.find<const ILiveEventQuery>();
                channel._serverID       = context._serverID;
                channel._pBus           = context._pBus;
                expected<void> channels = _service.initializeChannels( _settings._channel, channel );
                // 실패한 시작은 stop 이 거두지 않는다
                if ( channels.has_value() == false )
                {
                    _service.shutdown();
                    _logic.shutdown();
                }
                return channels;
            }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 저장소에 맡긴 서버 등록 · 배정 요청. */
            int32 getOpenJobCount() const override { return _logic.getPendingCount() + _service.getOpenJobCount(); }

            /** @brief 서버 목록 · 점검 공지 표에는 계정이 없다. */
            const IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; }

            void stop() override
            {
                if ( isStarted() == false )
                    return;
                _service.shutdown();
                _logic.shutdown();
            }

        private:
            ServerDirectoryLogic        _logic;
            ServerDirectoryService      _service;
            ChannelExperienceRateSource _experienceRate;
            ChannelRules                _channelRules;
            ServerDirectoryLogic::Desc  _settings;
        };
    } // namespace

    const OnlineServerKitAutoRegister<ServerDirectoryOnlineServerKit> s_serverDirectoryOnlineServerKitAutoRegister{ OnlineServerKitName::kServerDirectory };
} // namespace sw
