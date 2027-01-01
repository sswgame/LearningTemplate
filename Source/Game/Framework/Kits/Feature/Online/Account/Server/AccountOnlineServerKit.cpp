#include "pch.h"

#include "Core/Registry/DevOnlineExtension.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountDevExtension.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountService.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogic.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogicDesc.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginSecretVault.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginTicketAuthority.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/NetSecurityLoginCrypto.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/IPlatformLoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/PlatformLoginProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Sanction/ServiceSanctionState.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

// 계정 키트의 서버 조립 — 로그인 서비스 · 바인딩을 만들고 신원(디렉터리) · 접속 상태 · 세션 끊기 · 이름 찾기 · 외부 로그인 연동 조회를 문맥에 내놓는다.
// 설정은 `AccountKitConfig` 이고, 개발 설정의 값(가벼운 해시 · 개발 티켓 키)은 확장점 `AccountDevExtension`(개발 기능 DLL `DevFeature_Server_Account` 가 올린다)가 준다.

namespace sw
{
    namespace
    {
        /**
         * @class AccountOnlineServerKit
         * @brief 계정 키트의 서버 조립입니다. 로그인 서비스는 저장소 완료가 부르므로 저장소를 종료한 뒤(`shutdown`)에 종료합니다.
         */
        class AccountOnlineServerKit final : public OnlineServerKit<>
        {
        private:
            static constexpr uint64 kSeedRequestTag = 0; ///< 시드 가입의 요청 태그 — 바인딩의 호출 표에 없어 완료가 조용히 버려진다

        public:
            AccountOnlineServerKit()
                : _crypto{ &GameInstanceSubsystem::getSubsystem<INetSecurityProvider>() }
                , _hasher{ &GameInstanceSubsystem::getSubsystem<INetSecurityProvider>() }
                , _secretVault{}
                , _platformProviders{}
                , _loginLogic{}
                , _accountService{}
                , _nameIndex{}
                , _externalLinks{ &_crypto }
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                AccountKitConfig kitConfig;
                expected<void>   settings = entry.readSettings( kitConfig );
                if ( settings.has_value() == false )
                    return settings;
                LoginLogicDesc loginSettings;
                static_cast<LoginSettings&>( loginSettings ) = kitConfig._login;
                loginSettings._serverScope                   = ServiceKey<kServiceServerScopeFormat>{ context._serverDescriptor._serverID }.str();
                // 개발 설정은 DevOnline 단위가 있을 때만 받는다 — 그 단위가 없는 구성(배포)은 기동 오류다.
                const bool bDevOption = kitConfig._bLightPasswordHash || kitConfig._listSeedTestAccount.empty() == false;
                if ( bDevOption )
                {
                    const expected<const AccountDevExtension*> devExtension = DevOnlineExtension<AccountDevExtension>::getOrError();
                    if ( devExtension.has_value() == false )
                        return unexpected( devExtension.error() );
                    if ( kitConfig._bLightPasswordHash )
                        loginSettings._passwordHashParams = ( *devExtension )->_lightPasswordHashParams;
                    _listSeedAccount = kitConfig._listSeedTestAccount;
                }
                // 쓸 매개변수로 Argon2id 를 한 번 돌려 본다. 못 쓰는 OpenSSL(3.2 미만)이면 서버가 뜬 뒤 가입 · 로그인이 모두 kUnavailable 이 되니 여기서 멈춘다. 대체 해시는 두지 않는다.
                if ( _hasher.tryProbePasswordHash( loginSettings._passwordHashParams ) == false )
                    return unexpected( Error{ Error::Type::Unsupported, "the network security provider cannot compute Argon2id with the configured parameters (OpenSSL 3.2 or later is required)" } );
                Secret32       ticketKey; // 어느 길로 나가도 지운다
                expected<void> result = LoginTicketAuthority::readMasterKey( kitConfig._ticketKeySecretEnvironment, ticketKey.reveal() );
                if ( result.has_value() == false )
                    return result;
                // 비밀번호 해시는 작업 풀 위의 줄에서 돈다 — 이 프로세스(전용 서버 · 프로세스 안 서버 · 부하 봇은 엔진을 세운다)에 작업 풀이 없으면 기동 오류다(감사 O-3).
                TaskSubsystem* const pTaskManager = GameInstanceSubsystem::findSubsystem<TaskSubsystem>();
                if ( pTaskManager == nullptr )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the login service needs the task manager - password hashing does not run on store workers" } );
                expected<void> loginReady = _loginLogic.initialize( *context._pStore, _crypto, _hasher, *pTaskManager, loginSettings, ticketKey.reveal() );
                if ( loginReady.has_value() == false )
                    return loginReady;
                // 여기부터 실패하면 세운 로그인 서비스를 스스로 내린다 — 초기화에 실패한 키트는 shutdown 을 받지 않는다.
                expected<void> assembled =
                    createPlatformProviders( entry, context, kitConfig )
                        .and_then( [&]
                { return exposeAccount( context, entry, kitConfig ); } )
                        .and_then( [&]
                { return addTTLRule( context, entry, LoginStoreLogic::makeSessionTTLRule( kitConfig._expiredSessionTTL.getExpireAfter() ), kitConfig._expiredSessionTTL ); } );
                if ( assembled.has_value() == false )
                    shutdown();
                return assembled;
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
            {
                // 바인딩이 첫 틱에 호스트의 캐시 · 버스를 잇는다(접속 상태 · account.revoke). 탈퇴 정리에는 모든 키트의 훅을 넘긴다(모든 키트의 initialize 뒤다).
                if ( _loginLogic.setAccountDeletionListener( context._listAccountDeletionListener, context._pScheduler, context._pConfig->getBackfillRollout() ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the account kit refused the after-delete hooks of the kits (see the error log)" } );
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the account kit needs a cache (shared login attempt window and login nonces)" } );
                _loginLogic.attachCache( context._pRouter );
                return {};
            }

            void update( UnixMilliseconds now ) override
            {
                // 시드 계정은 첫 틱에 가입시킨다 — 서비스 시각이 필요하고, 완료(이미 있음 포함)는 요청 태그가 없어 바인딩이 조용히 버린다. 결과는 로그인으로 드러난다.
                if ( _listSeedAccount.empty() )
                    return;
                for ( const AccountSeedEntry& seed : _listSeedAccount )
                {
                    _loginLogic.seedAccount( LoginCredential{ seed._loginName, seed._password }, now, kSeedRequestTag, static_cast<uint64>( seed._accountID ) );
                }
                SW_LOG_INFO_ID( "AccountOnlineServerKit.SeededTestAccountDevelopment", "Seeded %# test account(s) (development setting _listSeedTestAccount)", static_cast<uint32>( _listSeedAccount.size() ) );
                _listSeedAccount.clear();
            }

            /** @brief 계정 키트의 표는 탈퇴 정리(`LoginStoreLogic::deleteAccount`)가 계정과 한 트랜잭션에 지운다 — 따로 훅이 없다. */
            const IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 맡긴 로그인 · 가입 · 티켓 요청(외부 확인 대기 포함). */
            int32 getOpenJobCount() const override { return _loginLogic.getPendingCount(); }

            void stop() override {}

            void shutdown() override
            {
                // 저장소를 종료하고 남은 완료를 돌린 뒤다 — 로그인 계약의 종료 순서(저장소 → 완료 → 서비스).
                if ( _accountService.has_value() )
                    _accountService->shutdown();
                _loginLogic.shutdown();
                _platformProviders.shutdown(); // 로그인 서비스가 빌려 쓰던 제공자다 — 서비스 뒤에 종료한다
                _secretVault.shutdown();       // 로그인 서비스가 빌려 쓰던 연동 비밀 도구다
            }

        private:
            /** @brief 바인딩을 호스트에 올리고 신원 · 접속 상태 · 세션 끊기 · 이름 찾기 · 외부 로그인 연동 조회를 문맥에 겁니다. */
            [[nodiscard]] expected<void> exposeAccount( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const AccountKitConfig& kitConfig )
            {
                _loginLogic.setRemoteConfig( context._pRemoteConfig );
                AccountService& accountService = _accountService.emplace( context._metricRegistry );
                accountService.initialize( &_loginLogic, kitConfig._server );
                return registerServerService( context, entry, &accountService )
                    .and_then( [&]
                { return exposeInterface<IAccountDirectory>( context, entry, _loginLogic ); } )
                    .and_then( [&]
                { return exposeInterface<AccountPresence>( context, entry, *accountService.getPresence() ); } )
                    .and_then( [&]
                { return exposeInterface<IAccountSessionControl>( context, entry, accountService.getSessionControl() ); } )
                    .and_then( [&]
                { return exposeInterface<IAccountNameIndex>( context, entry, _nameIndex ); } )
                    .and_then( [&]
                { return exposeInterface<IAccountExternalLinks>( context, entry, _externalLinks ); } );
            }

            /** @brief 제공자 설정 파일을 읽어 제공자를 만들고 로그인 서비스에 등록합니다. 파일을 정하지 않았으면 외부 로그인이 없습니다. */
            [[nodiscard]] expected<void> createPlatformProviders( const OnlineServerKitEntry& entry, const OnlineServerKitContext& context, const AccountKitConfig& kitConfig )
            {
                expected<void> result = _platformProviders.initialize( entry, context, kitConfig._platformProvidersFile, kitConfig._platformTrustFile );
                if ( result.has_value() == false )
                    return result;
                bool bNeedsSecretVault = false;
                for ( int32 index = 0; index < _platformProviders.getProviderCount(); ++index )
                {
                    if ( _loginLogic.registerPlatformProvider( _platformProviders.getProvider( index ) ) == false )
                        return unexpected( Error{ Error::Type::InvalidArgument, "platform login provider names must be unique and valid" } );
                    bNeedsSecretVault = bNeedsSecretVault || _platformProviders.getProvider( index )->supportsRevocation();
                }
                if ( bNeedsSecretVault == false )
                    return {};
                // 탈퇴 때 토큰을 철회하는 제공자가 있다 — 연동 비밀을 암호화할 키가 반드시 있어야 한다(개발용 키로 대신하지 않는다).
                if ( kitConfig._linkSecretKeySecretEnvironment.empty() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "a login provider revokes link secrets on account deletion - set _linkSecretKeySecretEnvironment" } );
                // 티켓 키는 게임 서버도 나눠 갖는다. 같은 비밀이면 게임 서버 하나가 새면 저장된 연동 비밀까지 풀린다.
                if ( kitConfig._linkSecretKeySecretEnvironment == kitConfig._ticketKeySecretEnvironment )
                    return unexpected( Error{ Error::Type::InvalidArgument, "_linkSecretKeySecretEnvironment must not name the ticket key secret (_ticketKeySecretEnvironment)" } );
                Secret32       vaultKey;
                expected<void> readMasterKeyResult = LoginTicketAuthority::readMasterKey( kitConfig._linkSecretKeySecretEnvironment, vaultKey.reveal() );
                if ( readMasterKeyResult.has_value() == false )
                    return readMasterKeyResult;
                _secretVault.initialize( &GameInstanceSubsystem::getSubsystem<INetSecurityProvider>(), vaultKey.reveal() );
                _loginLogic.setSecretVault( &_secretVault );
                return {};
            }

        private:
            NetSecurityLoginCrypto                           _crypto;
            NetSecurityPasswordHasher                        _hasher;
            LoginSecretVault                                 _secretVault;       ///< 로그인 서비스보다 오래 산다(먼저 선언)
            OnlineProviderGroup<PlatformLoginProviderConfig> _platformProviders; ///< 로그인 서비스보다 오래 산다(먼저 선언)
            LoginLogic                                       _loginLogic;
            optional<AccountService>                         _accountService; ///< 지표 레지스트리는 `initialize` 의 문맥에서야 받는다 — 그때 만든다(`exposeAccount`)
            AccountNameIndex                                 _nameIndex;
            AccountExternalLinks                             _externalLinks;
            vector<AccountSeedEntry>                         _listSeedAccount; ///< 첫 틱에 가입시킬 개발용 계정(`_listSeedTestAccount`)
        };
    } // namespace

    SW_DEFINE_DEV_ONLINE_EXTENSION( AccountDevExtension, "the Account kit development settings (_bLightPasswordHash, _listSeedTestAccount, empty _ticketKeySecretEnvironment; DevFeature_Server_Account)" )

    const OnlineServerKitAutoRegister<AccountOnlineServerKit> s_accountOnlineServerKitAutoRegister{ OnlineServerKitName::kAccount };
} // namespace sw
