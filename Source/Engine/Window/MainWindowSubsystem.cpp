#include "pch.h"

#include "Engine/Window/MainWindowSubsystem.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Process/Process.h"

#include "Engine/Base/EngineSubsystemHost.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Window/GenericWindow.h"

namespace sw
{
    bool MainWindowSubsystem::shouldRenderOffScreen( const CommandLine& commandLine )
    {
        if ( commandLine.isArgumentProvided( CommandLineArgument::UNATTENDED ) == false )
            return false;
        string showWindows;
        return ( Process::tryReadEnvironmentNonEmpty( "SW_SHOW_WINDOWS", showWindows ) && showWindows == "1" ) == false;
    }

    GenericWindow* MainWindowSubsystem::findMainWindow()
    {
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        return pWindowHost != nullptr ? pWindowHost->getWindow() : nullptr;
    }

    MainWindowSubsystem::MainWindowSubsystem()
        : _window{ nullptr }
        , _baseTitle{}
        , _framePacer{}
        , _titleTarget{ *this }
        , _pendingClientWidth{ 0 }
        , _pendingClientHeight{ 0 }
    {
    }

    MainWindowSubsystem::~MainWindowSubsystem() = default;

    bool MainWindowSubsystem::consumePendingClientSize()
    {
        if ( _pendingClientWidth == 0 )
            return true;
        const bool bSizeApplied = _window != nullptr && _window->getWidth() == _pendingClientWidth && _window->getHeight() == _pendingClientHeight;
        if ( bSizeApplied == false )
            return false;
        _pendingClientWidth  = 0;
        _pendingClientHeight = 0;
        return true;
    }

    void MainWindowSubsystem::shutdownSubsystem()
    {
        if ( _window == nullptr )
            return;
        _window->destroy();
        _window.reset();
    }

    SubsystemHostMask MainWindowSubsystem::getSubsystemHost() const
    {
        return EngineSubsystemHost::kClient;
    }

    const utf8* MainWindowSubsystem::getCurrentTitle() const
    {
        return _window->getTitle(); // getTitleTarget 이 창이 있을 때만 내놓는다
    }

    void MainWindowSubsystem::applyWindowTitle( const utf8* pTitle )
    {
        _window->setTitle( pTitle ); // 창 제목을 거는 유일한 곳(GenericWindow 의 friend)
    }

    bool MainWindowSubsystem::attach( unique_ptr<GenericWindow>& window )
    {
        if ( window == nullptr || _window != nullptr )
            return false;
        _window = std::move( window );
        return true;
    }
} // namespace sw

namespace sw
{
    // 주 창의 소유자: RHI 가 기본 창을 만들면 여기에 넘기고, App 이 직접 만든 창도 여기로 간다. RHI 보다 먼저 서고 나중에 내려간다(RHI 가 의존한다). 렌더러를 두는 호스트만.
    // 전용 서버 역할은 창 · RHI · 렌더러를 두지 않는다(`StartupSetup::_bDedicatedServer`). 칸은 늘 있어 서버의 자동화 · 입력 코드가 `findSubsystem` 으로 묻고 nullptr 을 받는다.
    SW_ENGINE_SUBSYSTEM_SLOT( MainWindowSubsystem );
    SW_ENGINE_SUBSYSTEM( MainWindowSubsystem, Startup, []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        if ( build._pStartupSetup->_bDedicatedServer )
            return;
        (void)scope.emplaceSubsystem<MainWindowSubsystem>();
    } );
} // namespace sw
