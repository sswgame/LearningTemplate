#include "pch.h"

#include "Engine/UI/Menu/PauseMenuScreen.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/UI/Menu/OptionsMenuScreen.h"
#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    namespace
    {
        struct PauseMenuScreenInternal
        {
            /** @brief 메뉴 밖(게임 · 호스트)이 처리하는 명령입니다. 전역 명령 표에 있을 때만 그 이름의 단추가 보인다. */
            static span<const hashed_string> getSessionCommands()
            {
                static const hashed_string s_arrCommand[] = { hashed_string( UIGlobalCommandRegistrySubsystem::kOpenGameRules ), hashed_string( UIGlobalCommandRegistrySubsystem::kLeaveMinigame ),
                                                              hashed_string( UIGlobalCommandRegistrySubsystem::kReturnToTitle ), hashed_string( UIGlobalCommandRegistrySubsystem::kQuitGame ) };
                return s_arrCommand;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    PauseMenuScreen::PauseMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
    {
    }

    PauseMenuScreen::~PauseMenuScreen() = default;

    bool PauseMenuScreen::onCommand( const hashed_string& command, Widget& source )
    {
        if ( command == hashed_string( "Resume" ) )
        {
            close();
            return true;
        }
        if ( command == hashed_string( OptionsMenuScreen::kOpenCommand ) )
        {
            UISubsystem* pUI = getUISystem();
            if ( pUI != nullptr )
                (void)OptionsMenuScreen::open( *pUI ); // 핸들은 쓰지 않는다. 열지 못하면 open 이 오류를 남긴다
            return true;
        }
        // 세션을 떠나는 명령은 메뉴를 닫고 전역 명령 표에 넘긴다 — 타이틀 씬이나 종료 뒤에 정지 메뉴(와 그 게임 시간 정지)가 남지 않게 한다.
        for ( const hashed_string& sessionCommand : PauseMenuScreenInternal::getSessionCommands() )
        {
            if ( command != sessionCommand )
                continue;
            if ( getUISystem() == nullptr )
                return false; // 화면 스택 밖의 화면이다 — 화면 디스패치가 경고한다
            UIGlobalCommandRegistrySubsystem& commands = engine::getSubsystem<UIGlobalCommandRegistrySubsystem>();
            if ( commands.hasCommand( command ) == false )
                return false; // 처리하는 쪽이 없다 — 화면 디스패치가 경고한다
            close();
            return commands.tryExecute( command, source );
        }
        return UIScreen::onCommand( command, source );
    }

    void PauseMenuScreen::onTick( float32 deltaSeconds )
    {
        UIScreen::onTick( deltaSeconds );
        if ( getUISystem() == nullptr )
            return;
        const UIGlobalCommandRegistrySubsystem& commands = engine::getSubsystem<UIGlobalCommandRegistrySubsystem>();
        for ( const hashed_string& sessionCommand : PauseMenuScreenInternal::getSessionCommands() )
        {
            commands.updateCommandButtonVisibility( getTree(), sessionCommand );
        }
    }
} // namespace sw
