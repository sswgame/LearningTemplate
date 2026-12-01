#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Foundation/TypeAliases.h"

#include "Editor/Common/EditorSubsystem.h"
#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "GameFramework/Kits/Feature/Online/Account/Runtime/AccountGMLogin.h"
#include "GameFramework/Kits/Feature/Online/Admin/Editor/AdminToolSubsystem.h"

// GM 도구 로그인 조립입니다 - GM Tool 패널의 계정 이름 · 비밀번호 칸을 계정 키트의 로그인 도우미(`AccountGMLogin`)에 잇습니다.
// GM 연결도 일반 계정 로그인을 거친다. 계정은 온라인 코어이므로 GM 확장이 계정 키트를 직접 안다. 예전에는 둘을 잇는 확장(`GF_EditorPlugin_AdminLogin`)이 따로 있었다(서버 온라인 조사 P9):
// - 패널이 연결을 누르면 `AdminToolSubsystem::connectWithLogin` 이 입력 칸의 값을 이 서브시스템의 처리기(`acceptCredentials`)에 넘긴다 → `AccountGMLogin::setCredentials`.
// - 연결이 Ready 가 될 때마다(`AdminToolConnection::registerLoginHook`) `AccountGMLogin::onReady` 가 로그인을 보낸다. 다시 연결된 경우는 계정 클라이언트가 보관한 토큰으로 스스로 재접속한다.
// - 프레임마다(`AdminToolSubsystem::registerFrameHook`) 응답을 꺼내 상태를 갱신한다. 비밀번호는 응답을 받으면 지운다.
// 한 계정은 연결 하나에만 붙으므로 GM 계정은 일반 플레이어 계정과 따로 쓴다. 계정 클라이언트 정보는 플랫폼 `editor` · 빌드 `1.0.0` 이다 - 서버의 빌드 확인은 플랫폼별 설정이 있을 때만 걸리고
// `editor` 플랫폼에는 운영이 최소 빌드를 두지 않는다.
namespace sw
{
    class OnlineServiceClient;
} // namespace sw

namespace sw::editor
{
    /**
     * @class AdminLoginSubsystem
     * @brief GM Tool 의 로그인 조립 서브시스템입니다.
     */
    class AdminLoginSubsystem final : public EditorSubsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "AdminLoginSubsystem";

        /** @brief GM 도구 계정 클라이언트 정보의 플랫폼 · 빌드입니다(파일 머리말). */
        static constexpr const utf8* kGMToolPlatform = "editor";
        static constexpr const utf8* kGMToolBuild    = "1.0.0";
        const utf8*                  getSubsystemName() const override { return kSubsystemName; }
        void                         resetToFreshEditor() override {} // 연결은 `AdminToolSubsystem` 이 닫고 자격은 다음 로그인이 덮는다

        AdminLoginSubsystem();
        AdminLoginSubsystem( const AdminLoginSubsystem& )            = delete; // 서비스 클라이언트가 계정 클라이언트를 가리킨다
        AdminLoginSubsystem& operator=( const AdminLoginSubsystem& ) = delete;

        /** @brief GM Tool 세션보다 뒤에 선다(세션에 처리기 · 훅을 걸어야 한다). */
        span<const utf8* const> getSubsystemDependencies() const override;
        /** @brief 세션에 처리기 · 로그인 훅 · 프레임 훅을 걸고 계정 클라이언트를 연결에 등록합니다. 세션이 없거나 등록이 실패하면 실패입니다(조립이 반쪽이면 서지 않는다). */
        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override;

        AccountGMLogin&       getLogin() { return _login; }
        const AccountGMLogin& getLogin() const { return _login; }

    private:
        bool acceptCredentials( string_view loginName, string_view password );
        void onReady( OnlineServiceClient& client );
        void onFrame();

    private:
        AccountGMLogin _login;
        Subscription   _credentialsSubscription;
        Subscription   _loginHookSubscription;
        Subscription   _frameHookSubscription;
    };
} // namespace sw::editor

namespace sw::editor
{
    AdminLoginSubsystem::AdminLoginSubsystem()
        : _login{}
        , _credentialsSubscription{}
        , _loginHookSubscription{}
        , _frameHookSubscription{}
    {
    }

    span<const utf8* const> AdminLoginSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { AdminToolSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemInitResult AdminLoginSubsystem::initializeSubsystem()
    {
        AdminToolSubsystem* pSession = findSubsystem<AdminToolSubsystem>();
        if ( pSession == nullptr )
        {
            // GM Tool 확장이 올라오지 않았다 - 이을 패널이 없다. 조립할 대상이 없는 것이라 에디터 기동을 멈추지 않는다.
            SW_LOG_WARNING_ID( "AdminLoginSubsystem.GMToolSessionNot", "The GM Tool session is not available - the GM login assembly stays idle" );
            return SubsystemInitResult::Succeeded;
        }
        AccountClientInfo info;
        info._build    = kGMToolBuild;
        info._platform = kGMToolPlatform;
        // 계정 클라이언트는 연결을 열기 전에 서비스 클라이언트에 등록해야 한다. 등록이 안 되면(영역 겹침) 로그인 없는 반쪽 조립이므로 서지 않는다.
        if ( _login.attach( pSession->getConnection().getServiceClient(), info ) == false )
        {
            SW_LOG_ERROR_ID( "AdminLoginSubsystem.GMLoginAssemblyCould", "The GM login assembly could not attach the account client to the GM connection" );
            return SubsystemInitResult::Failed;
        }
        _credentialsSubscription = pSession->registerCredentialsHandler( SW_DELEGATE_METHOD( AdminToolSubsystem::CredentialsHandler, &AdminLoginSubsystem::acceptCredentials, this ) );
        _loginHookSubscription   = pSession->getConnection().registerLoginHook( SW_DELEGATE_METHOD( AdminToolConnection::LoginHook, &AdminLoginSubsystem::onReady, this ) );
        _frameHookSubscription   = pSession->registerFrameHook( SW_DELEGATE_METHOD( AdminToolSubsystem::FrameHook, &AdminLoginSubsystem::onFrame, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void AdminLoginSubsystem::shutdownSubsystem()
    {
        _frameHookSubscription.reset();
        _loginHookSubscription.reset();
        _credentialsSubscription.reset();
    }

    bool AdminLoginSubsystem::acceptCredentials( string_view loginName, string_view password )
    {
        return _login.setCredentials( loginName, password );
    }

    void AdminLoginSubsystem::onReady( OnlineServiceClient& client )
    {
        _login.onReady( client );
    }

    void AdminLoginSubsystem::onFrame()
    {
        _login.update();
    }

    SW_EDITOR_SUBSYSTEM( AdminLoginSubsystem, 9250 );
} // namespace sw::editor
