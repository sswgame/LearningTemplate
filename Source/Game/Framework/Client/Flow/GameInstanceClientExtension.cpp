#include "pch.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"
#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/UISubsystem.h"

#include "Game/Framework/Client/Flow/GameSessionCommands.h"
#include "Game/Framework/Client/Flow/LoadingScreenSubsystem.h"
#include "Game/Framework/Client/Replay/ReplayBarHostSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/IGameInstanceClientExtension.h"
#include "Game/Framework/Runtime/Base/Flow/ILoadingScreen.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameDef.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    void GameSessionCommands::registerCommands( GameSceneSubsystem& flow, UIGlobalCommandRegistrySubsystem& commands )
    {
        // "시작" 은 늘 건다 — 메인 메뉴는 타이틀 씬이 아닌 씬(시나리오의 첫 씬)에서도 열릴 수 있고, 입구 씬은 시작 맵으로 떨어진다(`getEntranceScene`).
        flow.holdSessionCommand( commands.registerCommand( hashed_string( UIGlobalCommandRegistrySubsystem::kStartGame ), SW_DELEGATE_METHOD( UICommandDelegate, &GameSceneSubsystem::onStartGameCommand, &flow ) ) );
        // 타이틀 씬이 없는 게임은 "타이틀로" 를 걸지 않는다(단추가 접힌 채다).
        if ( flow.hasTitleScene() == false )
            return;
        flow.holdSessionCommand( commands.registerCommand( hashed_string( UIGlobalCommandRegistrySubsystem::kReturnToTitle ),
                                                           SW_DELEGATE_METHOD( UICommandDelegate, &GameSceneSubsystem::onReturnToTitleCommand, &flow ) ) );
    }

    namespace
    {
        /** @brief 게임 인스턴스의 클라이언트 전용 부분입니다. 상태가 없다 — 세운 것은 게임 범위 · 씬 흐름이 든다. */
        class GameInstanceClientExtension final : public IGameInstanceClientExtension
        {
        public:
            ILoadingScreen* emplaceLoadingScreen( SubsystemCollection& gameScope ) override { return &gameScope.emplaceSubsystem<LoadingScreenSubsystem>().getLoadingScreen(); }
            void            emplaceReplayBarHost( SubsystemCollection& gameScope, ReplaySubsystem& replay ) override { gameScope.emplaceSubsystem<ReplayBarHostSubsystem>( replay ); }

            void registerSessionCommands( GameSceneSubsystem& flow ) override
            {
                // 창이 없는 클라이언트 호스트(헤드리스)에는 UI 가 없다 — UI 전역 명령 표도 쓰지 않는다.
                if ( GameInstanceSubsystem::findSubsystem<UISubsystem>() == nullptr )
                    return;
                GameSessionCommands::registerCommands( flow, GameInstanceSubsystem::getSubsystem<UIGlobalCommandRegistrySubsystem>() );
            }

            void offerRefusedStatsDiscard() override
            {
                UISubsystem* const                pUI      = GameInstanceSubsystem::findSubsystem<UISubsystem>();
                const PlayerStatsSubsystem* const pStats   = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
                const bool                        bRefused = pStats != nullptr && pStats->hasRefusedStats();
                if ( pUI == nullptr || bRefused == false )
                    return;
                ConfirmDialogDesc desc;
                desc._title        = SW_LOCKEYREF( "PlayerStats", "UnreadableTitle" );
                desc._message      = SW_LOCKEYREF( "PlayerStats", "UnreadableMessage" );
                desc._acceptText   = SW_LOCKEYREF( "PlayerStats", "Discard" );
                desc._cancelText   = SW_LOCKEYREF( "UIMenu", "Cancel" );
                desc._bFocusCancel = true; // 버린 기록은 되돌릴 수 없다
                // 창은 답하면 스스로 닫고, 게임 인스턴스가 끝나면 UI 시스템이 닫는다 — 핸들을 쥘 쪽이 없다.
                (void)ConfirmDialogScreen::open( *pUI, desc, SW_DELEGATE_LAMBDA( ConfirmDialogScreen::ResultDelegate, []( ConfirmDialogResult result )
                {
                    PlayerStatsSubsystem* const pAnswered = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
                    if ( result != ConfirmDialogResult::Accepted || pAnswered == nullptr )
                        return;
                    pAnswered->discardRefusedStats();
                    (void)pAnswered->save(); // 실패는 save 가 알린다
                } ) );
            }

            bool openMinigameUI( ScopedGameFeature& scope, const MinigameDef& definition ) override
            {
                UISubsystem* const pUI = GameInstanceSubsystem::findSubsystem<UISubsystem>();
                if ( pUI == nullptr ) // 창이 없는 클라이언트 호스트(헤드리스)에는 열 화면이 없다
                    return true;
                // 미니게임이 켜진 동안만 일시정지 메뉴에 "미니게임 나가기" 가 보인다 — 덮이면 덮은 미니게임의 것이 걸린다.
                const shared_ptr<Subscription> pLeaveCommand = sw::make_shared<Subscription>( GameInstanceSubsystem::getSubsystem<UIGlobalCommandRegistrySubsystem>().registerCommand(
                    hashed_string( UIGlobalCommandRegistrySubsystem::kLeaveMinigame ), SW_DELEGATE_LAMBDA( UICommandDelegate, []( const hashed_string&, Widget& )
                { GameInstanceSubsystem::getSubsystem<MinigameSubsystem>().requestQuit(); } ) ) );
                scope.addCleanup( SW_DELEGATE_LAMBDA( Delegate<void()>, [pLeaveCommand]()
                { pLeaveCommand->reset(); } ) );
                if ( definition._uiTheme.empty() == false )
                {
                    UIThemeSubsystem* const pThemes = &GameInstanceSubsystem::getSubsystem<UIThemeSubsystem>();
                    if ( pThemes->setGameTheme( definition._uiTheme ) == false )
                    {
                        SW_LOG_ERROR_ID( "GameInstanceClientExtension.MinigameThemeNotSet", "미니게임 '%#': UI 테마 '%#' 를 걸지 못했습니다(위 기록을 보세요)", definition._name.c_str(), definition._uiTheme.c_str() );
                        return false;
                    }
                    scope.addCleanup( SW_DELEGATE_LAMBDA( Delegate<void()>, [pThemes]()
                    { (void)pThemes->setGameTheme( hashed_string{} ); } ) ); // 빈 이름(풀기)은 지지 않는다
                }
                for ( const DataPath& document : definition._listUI )
                {
                    const shared_ptr<UIOwnedScreen> pScreen = sw::make_shared<UIOwnedScreen>( *pUI, pUI->openScreen<UIScreen>( document.get() ) );
                    if ( pScreen->isHeld() == false )
                    {
                        SW_LOG_ERROR_ID( "GameInstanceClientExtension.MinigameUINotOpened", "Minigame '%#': UI document '%#' could not be opened (see the messages above)", definition._name.c_str(),
                                         document.c_str() );
                        return false;
                    }
                    scope.addCleanup( SW_DELEGATE_LAMBDA( Delegate<void()>, [pScreen]()
                    { pScreen->reset(); } ) );
                }
                return true;
            }
        };

        GameInstanceClientExtension                      s_gameInstanceClient;
        const IGameInstanceClientExtension::AutoRegister s_gameInstanceClientAutoRegister{ &s_gameInstanceClient };
    } // namespace
} // namespace sw
