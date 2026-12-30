#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Network/Session/NetConnectSecurity.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountConnectAuthenticator.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginTicketAuthority.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/NetSecurityLoginCrypto.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IConnectAdmission.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "sw/config/ScriptReadMembers/AccountKitConfig.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

// 계정 키트의 게임 서버 조립(`gameConnect`) — 전용 게임 서버의 UDP 게임 포트가 로그인 서버가 낸 접속 티켓만 받게 한다.
// 로그인 서버와 같은 주 키로 티켓 확인기(`LoginTicketAuthority`)만 세우고(저장소 없음), 접속 인증기를 엔진의 자리(`NetConnectSecurity`)에 묶는다.
// 서버 설정 `_bGameConnectTicket` 이 게임 포트를 그 자리에 잇는다. 설정에 있는 키트가 낸 받아들이기 정책을 모두 지난 계정만 받는다
// (매칭 키트의 `gameServer` 는 배정받은 계정만, 서버 디렉터리 키트는 이 서버 종류의 점검 허용 계정만). 정책이 없으면 티켓이 맞는 모든 계정을 받는다.
// 설정은 `AccountGameConnectKitConfig` 이다.

namespace sw
{
    namespace
    {
        /**
         * @class AccountGameConnectOnlineServerKit
         * @brief 게임 포트의 접속 티켓 확인 조립입니다. 인증기는 네트워크 스레드에서 불리므로 시각만 서버 루프가 넣는다.
         */
        class AccountGameConnectOnlineServerKit final
            : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<>, OnlineKitUnordered<>, OnlineKitImplementationList<const IConnectAdmission>>
        {
        public:
            AccountGameConnectOnlineServerKit()
                : _crypto{ &GameInstanceSubsystem::getSubsystem<INetSecurityProvider>() }
                , _ticketAuthority{}
                , _pAuthenticator{}
                , _serverName{}
                , _pSecurity{ nullptr }
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& /*context*/, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                AccountGameConnectKitConfig kitConfig;
                expected<void>              result = entry.readSettings( kitConfig );
                if ( result.has_value() == false )
                    return result;
                if ( kitConfig._serverName.empty() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "gameConnect needs _serverName - the name game tickets are issued for" } );
                _serverName = std::move( kitConfig._serverName );
                uint8          arrTicketKey[LoginTicketAuthority::kMasterKeySize];
                expected<void> readMasterKeyResult = LoginTicketAuthority::readMasterKey( kitConfig._ticketKeySecretEnvironment, arrTicketKey );
                if ( readMasterKeyResult.has_value() == false )
                    return readMasterKeyResult;
                _ticketAuthority.initialize( &_crypto, arrTicketKey );
                Memory::secureZero( arrTicketKey, sizeof( arrTicketKey ) );
                return {};
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& ) override
            {
                // 받아들이기 정책은 매칭 키트(`gameServer`)와 서버 디렉터리 키트가 `initialize` 에서 내놓는다 — 없으면 티켓이 맞는 계정은 모두 받는 서버다.
                const span<const IConnectAdmission* const> listAdmission = interfaces.getImplementationList<const IConnectAdmission>();
                for ( const IConnectAdmission* pAdmission : listAdmission )
                {
                    // 매칭이 배정하는 서버의 티켓 이름은 서버 id 다. 다르면 받은 티켓이 모두 거절되므로 기동을 멈춘다.
                    if ( pAdmission->needsServerIDTicketName() && _serverName != ServiceKeyUtil::makeHex64( context._serverID ) )
                        return unexpected( Error{ Error::Type::InvalidArgument, "gameConnect _serverName of a matchmaking game server must be its _serverID as 16 hex digits", _serverName } );
                }
                _pAuthenticator = make_unique<AccountConnectAuthenticator>( &_ticketAuthority, hashed_string( _serverName.c_str() ), listAdmission );
                _pAuthenticator->setNow( context._now );
                // 접속 보안 자리는 엔진의 네트워크 세션이 들고 있다(서비스).
                NetSessionSubsystem* pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
                if ( pNetSession == nullptr )
                {
                    _pAuthenticator.reset();
                    return unexpected( Error{ Error::Type::InvalidArgument, "gameConnect needs the engine net session service to bind the game connect authenticator" } );
                }
                NetConnectSecurity& security = pNetSession->getConnectSecurity();
                if ( security.registerAuthenticator( _pAuthenticator.get() ) == false )
                {
                    _pAuthenticator.reset();
                    return unexpected( Error{ Error::Type::InvalidArgument, "gameConnect could not bind the game connect authenticator (another assembly already did)" } );
                }
                _pSecurity = &security;
                return {};
            }

            void update( UnixMilliseconds now ) override
            {
                if ( _pAuthenticator != nullptr )
                    _pAuthenticator->setNow( now );
            }

            /** @brief 게임 접속 인증은 영속 표가 없다(티켓만 확인한다). */
            const IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; }

            void stop() override
            {
                // 풀고 나면 엔진 자리가 이 인증기를 부르지 않는다(자리의 잠금) — 그다음에 내린다.
                if ( _pSecurity != nullptr )
                    _pSecurity->unregisterAuthenticator( _pAuthenticator.get() );
                _pSecurity = nullptr;
                _pAuthenticator.reset();
            }

        private:
            NetSecurityLoginCrypto                  _crypto;
            LoginTicketAuthority                    _ticketAuthority;
            unique_ptr<AccountConnectAuthenticator> _pAuthenticator;
            string                                  _serverName;
            NetConnectSecurity*                     _pSecurity; ///< 인증기를 묶은 세션의 접속 보안 자리(묶지 않았으면 nullptr)
        };
    } // namespace

    const OnlineServerKitAutoRegister<AccountGameConnectOnlineServerKit> s_accountGameConnectOnlineServerKitAutoRegister{ OnlineServerKitName::kGameConnect };
} // namespace sw
