#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IUserContentModeration.h"
#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentService.h"
#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentStoreLogic.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionListener.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

// 사용자 제작 콘텐츠 공유 키트의 서버 조립 — 서비스를 호스트에 걸고, 시작 때 저장소와 캐시 라우터(올리기 · 신고 창)를 잇는다. 설정은 `UserContentKitConfig` 이다.
// 계정 키트는 선택이다: 있으면 올린 계정의 표시 이름을 목록에 싣고, 없으면 이름이 빈 글이다.
// GM 키트가 신고된 콘텐츠를 내리는 창구(`IUserContentModeration`)를 내놓는다.

namespace sw
{
    namespace
    {
        /** @class UserContentModeration @brief GM 키트에 내놓는 내리기 창구입니다. 규칙은 `UserContentStoreLogic::stageTakeDown` 에 있다. */
        class UserContentModeration final : public IUserContentModeration
        {
        public:
            [[nodiscard]] ServiceStoreResult stageTakeDown( IServiceStoreConnection& connection, string_view contentKey, ServiceTransaction& inoutTransaction,
                                                            AccountID& outAuthorID ) const override
            {
                return UserContentStoreLogic::stageTakeDown( connection, contentKey, inoutTransaction, outAuthorID );
            }
        };

        /** @class UserContentOnlineServerKit @brief 사용자 제작 콘텐츠 공유 키트의 서버 조립입니다. */
        class UserContentOnlineServerKit final : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<IAccountDirectory>>
        {
        public:
            UserContentOnlineServerKit()
                : _service{}
                , _config{}
                , _moderation{}
                , _accountDeletionListener{}
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                expected<void> settings = entry.readSettings( _config );
                if ( settings.has_value() == false )
                    return settings;
                return registerServerService( context, entry, &_service )
                    .and_then( [&]
                { return exposeInterface<const IUserContentModeration>( context, entry, _moderation ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, UserContentStoreLogic::makeReportedTTLRule( _config._reportedTTL.getExpireAfter() ), _config._reportedTTL ); } );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the user content kit needs a cache (per-account upload and report windows across servers)" } );
                if ( _service.initialize( *context._pStore, _config, interfaces.find<IAccountDirectory>(), context._metricRegistry ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the user content service refused its settings (it logged which one)" } );
                _service.attachCache( *context._pRouter ); // 호스트가 선 뒤에야 라우터가 있다
                return {};
            }

            /** @brief 탈퇴한 계정이 올린 콘텐츠(머리 · 바이트 · 계정 색인)와 신고한 표식을 지운다(`UserContentStoreLogic::deleteAccount`). */
            const IAccountDeletionListener* getAccountDeletionListener() const override { return &_accountDeletionListener; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 끝나지 않은 호출과 맡긴 저장 일. */
            int32 getOpenJobCount() const override { return _service.getOpenJobCount(); }

            void stop() override
            {
                // 창 셈을 기다리던 호출을 끝내고 맡긴 저장 일을 회수한다 — 저장소를 종료하기 전.
                if ( isStarted() )
                    _service.shutdown();
            }

        private:
            UserContentService                                                                                              _service;
            UserContentKitConfig                                                                                            _config;
            UserContentModeration                                                                                           _moderation;
            AccountDeletionListenerFunction<&UserContentStoreLogic::deleteAccount, IAccountDeletionListener::kFirstVersion> _accountDeletionListener;
        };
    } // namespace

    const OnlineServerKitAutoRegister<UserContentOnlineServerKit> s_userContentOnlineServerKitAutoRegister{ OnlineServerKitName::kUserContent };
} // namespace sw
