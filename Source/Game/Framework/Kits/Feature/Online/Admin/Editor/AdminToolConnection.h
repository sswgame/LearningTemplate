/**
 * @file AdminToolConnection.h
 * @brief GM 도구가 서버의 GM 포트(`ServerConfig::_adminServicePort`)에 거는 연결입니다. 전송, 서비스 클라이언트, `AdminClient`, 계정 로그인(`AccountGMLogin`)을 한 덩어리로 들고 틱합니다.
 * @details 서버가 GM 리슨을 따로 열면(`_adminServicePort` 가 0 보다 큼) GM 서비스는 그 포트의 연결만 받는다. 이 연결은 그 주소 하나(`host:port`)로 건다.
 *          GM 연결도 일반 계정 로그인을 거친다(계정은 온라인 코어라 이 확장이 계정 키트에 의존한다). 연결이 Hello 를 마칠 때마다(다시 연결한 뒤 포함) `AccountGMLogin::onReady` 가 로그인을 보낸다.
 *          계정 이름 · 비밀번호를 정하지 않았으면 로그인하지 않은 채 `Ready` 에서 멈추고, 서버가 GM 명령을 `NotLoggedIn` 으로 거절한다.
 *          한 계정은 연결 하나에만 붙으므로 플레이어 포트와 GM 포트에 같은 계정으로 함께 로그인하지 못한다(GM 계정을 따로 쓴다).
 *          계정 클라이언트 정보는 플랫폼 `editor` · 빌드 `1.0.0` 이다. 서버의 빌드 확인은 플랫폼별 설정이 있을 때만 걸리고 운영은 `editor` 플랫폼에 최소 빌드를 두지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountGMLogin.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Editor/AdminClient.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief GM 연결의 상태입니다. */
    ENUM()
    enum class AdminToolConnectionState : uint8
    {
        Disconnected = 0,
        Connecting, ///< 연결을 걸었고 Hello 를 기다린다
        Ready,      ///< Hello 가 끝났다(로그인은 `AccountGMLogin` 이 보낸다)
        Failed      ///< 주소를 읽지 못했거나 전송을 못 띄웠거나 스키마 해시가 다르다. 다시 `open` 하기 전에는 아무것도 하지 않는다
    };

    /**
     * @class AdminToolConnection
     * @brief GM 포트로 가는 연결 하나입니다. 에디터 프레임마다 `update` 를 부릅니다.
     */
    class AdminToolConnection
    {
    public:
        AdminToolConnection();
        ~AdminToolConnection();
        AdminToolConnection( const AdminToolConnection& )            = delete; // 서비스 클라이언트가 AdminClient 를 가리킨다
        AdminToolConnection& operator=( const AdminToolConnection& ) = delete;

        /**
         * @brief @p address("1.2.3.4:5678", 포트 필수)로 연결을 시작합니다. 이미 열려 있으면 먼저 닫습니다.
         * @param gameBuild Hello 에 싣는 빌드 글(64 B 이하)이다.
         * @param tlsTrustFile 서버 인증서를 믿을 CA 번들 PEM. 비면 Dev 만 개발용 인증서를 믿는다(서버 서비스 스트림은 GM 포트도 늘 TLS 이다).
         * @return 주소를 읽지 못했거나 전송을 띄우지 못하면 그 이유이며 상태는 `Failed` 입니다.
         */
        [[nodiscard]] expected<void> open( string_view address, string_view gameBuild, string_view tlsTrustFile = {} );
        void                         close();
        /** @brief 전송 · 요청 시한 · 다시 연결과 로그인 응답을 돌립니다. 닫혀 있으면 아무것도 하지 않습니다. */
        void update( MonotonicMilliseconds now );
        /** @brief 이 연결의 GM 계정 로그인입니다. 계정 이름 · 비밀번호는 연결을 열기 전에 `setCredentials` 로 정한다. */
        AccountGMLogin&       getLogin() { return _login; }
        const AccountGMLogin& getLogin() const { return _login; }

        AdminToolConnectionState getState() const { return _state; }
        /** @brief 연결을 걸 수 있으면 true 입니다(닫혀 있거나 실패한 뒤). */
        bool canOpen() const { return _state == AdminToolConnectionState::Disconnected || _state == AdminToolConnectionState::Failed; }
        /** @brief 상태를 글로 적습니다(패널 표시용). */
        const utf8* getStateText() const;
        /** @brief 열려 있지 않으면 nullptr 입니다. `AdminToolSubsystem::useLiveClient` 에 건다. */
        AdminClient* getAdminClient() { return _state == AdminToolConnectionState::Disconnected || _state == AdminToolConnectionState::Failed ? nullptr : &_admin; }

    private:
        static constexpr const utf8* kGMToolPlatform = "editor"; ///< GM 도구 계정 클라이언트 정보(파일 머리말)
        static constexpr const utf8* kGMToolBuild    = "1.0.0";

        unique_ptr<ITLSContext>      _tlsContext; ///< `_client` 가 빌린다 — 먼저 선언해 나중에 지운다
        unique_ptr<IStreamTransport> _pTransport;
        OnlineServiceClient          _client;
        AdminClient                  _admin;
        AccountGMLogin               _login; ///< `_client` 에 계정 클라이언트를 등록한다
        AdminToolConnectionState     _state;
        uint8                        _bServiceRegistered : 1;
        uint8                        _bReadyReported     : 1;
    };
} // namespace sw::editor
