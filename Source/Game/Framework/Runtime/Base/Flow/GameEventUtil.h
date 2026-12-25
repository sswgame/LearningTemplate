/**
 * @file GameEventUtil.h
 * @brief EventDispatcherSubsystem 채널 "game" 의 장르 공통 수명주기 이벤트와, 이벤트를 그 채널에 내는 단일 경로(`GameEventUtil` — 버스 스레드면 즉시, 아니면 큐)를 정의합니다.
 * @details 프레임워크가 정해진 시점에 이 이벤트를 낸다.
 *          모두 `GameEventUtil::send` 로 내며, 틱 밖의 버스 스레드면 즉시, 아니면(다른 스레드 · 틱 본문) 다음 `processEvents` 에서 전달된다.
 *          - `SaveGameSavedEvent` 와 `SaveGameLoadedEvent`: `SaveGameSubsystem::save` 과 `load`(자동 저장 되돌리기 `AutosaveController::restoreLatest` · `restoreCheckpoint` 도 같은 적용 길)이 맡긴 슬롯 쓰기 · 읽기가 끝난 뒤 낸다 — 세이브가 다른 씬이면 그 씬이 열려 적용한 뒤다. 성공과 실패 모두 낸다.
 *          - `SceneLoadCompletedEvent`: 게임 이동 씬 로드가 활성 씬이 되었거나 실패한 뒤의 첫 `GameInstance::update` 에서 낸다. 요청은 씬 매니저가 알린다(`SceneSubsystem::onSceneLoadRequested`).
 *
 *          언리얼의 `FCoreUObjectDelegates::PostLoadMapWithWorld` 에 해당한다. 낼 시점이 없는 이벤트(일시정지 등)는 두지 않는다.
 *          다른 채널 이벤트는 킷이 자기 헤더에 둔다(`ActionCombatRoom.h` 의 룸 이벤트). 유닛의 피해(`DamageAppliedEvent`)는 `AbilityEventData.h` 다.
 *          `SceneSubsystem` 를 직접 불러 한 씬 로드는 레벨 이벤트를 내지 않는다. 엔진은 GameFramework 를 모르기 때문이다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Event/EventBase.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{

    // ------------------------------------------------------------------------------
    // 2) 세이브와 로드: GameInstance
    // ------------------------------------------------------------------------------
    /** @brief 게임 상태 저장(`SaveGameSubsystem::save`)이 끝났음을 알립니다. 실패는 `LoadingScreenSubsystem` 가 대화 상자로 알린다. */
    struct SW_GAME_API SaveGameSavedEvent final : EventBase
    {
        string _slot;             ///< 쓴(쓰려 한) 로컬 저장 슬롯 이름
        bool   _bSuccess{ true }; ///< 슬롯을 끝까지 썼으면 true
        SW_DECLARE_GAMEPLAY_EVENT( SaveGameSavedEvent );
    };

    /** @brief 게임 상태 불러오기(`SaveGameSubsystem::load`)가 끝났음을 알립니다. 실패는 `LoadingScreenSubsystem` 가 대화 상자로 알린다. 되살린 상태는 컴포넌트가 복원 길로 직접 받는다. */
    struct SW_GAME_API SaveGameLoadedEvent final : EventBase
    {
        string   _slot;                 ///< 읽은(읽으려 한) 로컬 저장 슬롯 이름
        bool     _bSuccess{ true };     ///< 씬과 상태를 모두 복원했으면 true
        bool     _bSuperseded{ false }; ///< 플레이어가 뒤에 고른 이동(타이틀로 · 다른 슬롯)이 물렸다 — 실패로 알릴 것이 아니다
        Duration _awayTime{};           ///< 이 세이브를 쓴 뒤 게임이 꺼져 있던 시간입니다. 같은 실행에서 읽었거나 실패면 0 입니다(방치 진행)
        SW_DECLARE_GAMEPLAY_EVENT( SaveGameLoadedEvent );
    };

    // ------------------------------------------------------------------------------
    // 3) 레벨(씬) 로드: GameInstance
    // ------------------------------------------------------------------------------
    /** @brief 맡긴 씬 로드가 끝났음을 알립니다. 성공이면 그 씬이 이미 활성 씬입니다. 실패는 로딩 화면 컨트롤러(`LoadingScreenSubsystem`)가 대화 상자로 알린다. */
    struct SW_GAME_API SceneLoadCompletedEvent final : EventBase
    {
        string _levelName;        ///< 요청했던 씬 경로
        bool   _bSuccess{ true }; ///< 활성 씬이 되었으면 true. 읽지 못했거나 뒤 요청에 밀렸으면 false
        SW_DECLARE_GAMEPLAY_EVENT( SceneLoadCompletedEvent );
    };

    /**
     * @struct GameEventUtil
     * @brief 게임플레이 이벤트를 "game" 채널(`GameEventUtil::getGameEventChannel`)에 냅니다.
     * @details 언리얼의 델리게이트(`OnTakeAnyDamage`, GameMode 의 브로드캐스트)처럼 즉시 알리는 것이 기본입니다(`publish`). HP 바,
     *          피해 숫자가 같은 프레임에 받습니다. 버스(구독 · 발행)는 큐를 비우는 스레드 전용이라(`EventDispatcherSubsystem::isBusThread`), 다른 스레드에서
     *          불리면 큐에 싣습니다(`push`, 다음 `processEvents`). 틱 본문(이 스레드의 틱 표지가 선 동안)도 게임 스레드든 워커든 큐에 싣는다.
     *          구독자(HUD · 카메라 흔들림)가 씬을 바꾸므로 틱 중에 바로 부르면 틱 표지 단언(`GameObject::getMutableManager`)에 걸리고, 병렬 틱에서
     *          어느 스레드가 그 항목을 돌았는지에 따라 즉시 · 큐가 갈리지도 않는다(언리얼 Mass 가 처리기 안의 신호를 명령 버퍼로 모으는 자리).
     *          이벤트 버스가 붙지 않은 프로세스(도구 · 테스트)에서는 아무것도 하지 않습니다.
     */
    struct GameEventUtil
    {
        template <typename TEvent>
        static void send( const TEvent& event )
        {
            EventDispatcherSubsystem* pDispatcher = game::findSubsystem<EventDispatcherSubsystem>();
            if ( pDispatcher == nullptr )
                return;
            if ( pDispatcher->isBusThread() && StructuralChangeBuffer::getTickingObject() == nullptr )
                pDispatcher->publish( GameEventUtil::getGameEventChannel(), event );
            else
                pDispatcher->push( GameEventUtil::getGameEventChannel(), event );
        }

        // ------------------------------------------------------------------------------
        // 1) 채널: EventDispatcherSubsystem "game"
        // ------------------------------------------------------------------------------
        /** @brief 게임플레이 이벤트가 오가는 채널 이름("game")을 반환합니다. */
        static hashed_string getGameEventChannel()
        {
            static const hashed_string kChannel{ "game" };
            return kChannel;
        }
    };
} // namespace sw
