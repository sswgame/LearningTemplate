/**
 * @file AutoPlayPossession.h
 * @brief 디렉터가 자동 플레이 스위치에 맞춰 플레이어 폰을 AI 조종자와 플레이어 조종자 사이에서 옮기는 일입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    class AIControllerComponent;
    class GameObject;
    class GameObjectManager;
    class PawnComponent;

    /**
     * @class AutoPlayPossession
     * @brief 디렉터 하나가 드는 자동 플레이 조종자 칸입니다. 게임 스레드에서만 씁니다.
     * @details 맞출 일이 있는지는 폰을 지금 쥔 조종자에서 구하고 "적용한 스위치" 사본을 따로 들지 않는다. 언리얼이 `APawn::Controller` 하나를 복제하고
     *          유니티 Netcode 동기화 변수 · Godot `MultiplayerSynchronizer` 가 값 하나만 맞추는 것처럼 사실은 한 곳에 있다.
     *          AI 조종자는 켜져 있는 동안만 산다(끄면 플레이어 조종자에게 돌려주고 지운다).
     *          디렉터는 규칙에서 `isStale` 로 플러시를 잡고(`hasPendingSpawn`), 틱 뒤 플러시에서 `sync` 를 부르며, 스폰한 것을 걷은 뒤(`onViewsDespawned`) `reset` 을 부른다.
     *          스폰은 디렉터의 `spawnPrefab`(파생 열쇠 · 정리 목록)이 하므로 부르는 쪽이 `GameObject*` 를 돌려주는 호출 하나로 넘긴다.
     *          탈것처럼 캐릭터 폰을 놓는 것이 정상인 게임은 그동안 폰을 넘기지 않는다(꺼진 채 빈 폰이면 플레이어에게 돌려준다).
     */
    class SW_GAME_API AutoPlayPossession
    {
    public:
        AutoPlayPossession();

        /**
         * @brief @p pPawn 을 쥔 조종자가 스위치 @p bAutoPlay 와 어긋났으면 true 입니다. 폰이 없으면 맞출 것이 없어 false 다.
         * @details 켜졌는데 비었거나 플레이어가 쥔 폰을 이 칸의 AI 가 쥐지 않았거나(컷신 · 다른 AI 가 쥔 동안은 기다린다), 꺼졌는데 AI 가 쥐었거나 아무도 쥐지 않았으면 어긋났다. 프리팹이 AI 조종자를 세우지 못한 뒤에는 켜진 동안 다시 시도하지 않는다.
         */
        [[nodiscard]] bool isStale( const GameObjectManager& manager, const PawnComponent* pPawn, bool bAutoPlay ) const;

        /**
         * @brief AI 조종자를 찾고, 없으면 @p spawn() 이 세운 오브젝트를 받아 둡니다. 세운 것에 `AIControllerComponent` 가 없으면 오류를 남기고 지운 뒤 nullptr 다.
         * @details 복원이 저장한 차례대로 조종자를 다시 세울 때도 부른다(빙의는 다음 `sync`).
         */
        template <typename TSpawn>
        AIControllerComponent* ensureController( GameObjectManager& manager, TSpawn&& spawn )
        {
            AIControllerComponent* pController = findController( manager );
            if ( pController == nullptr && _bRefused == SW_FALSE )
                pController = acceptSpawned( manager, spawn() );
            return pController;
        }

        /**
         * @brief 틱 뒤 플러시: 켜졌으면 AI 조종자(없으면 @p spawn 으로 세운다)가 @p pawn 을 쥐고, 꺼졌으면 플레이어 0 의 조종자가 되찾고 AI 를 지웁니다.
         * @return 이 칸의 AI 조종자입니다. 꺼졌거나 세우지 못했으면 nullptr 다. 컷신 · 다른 AI 가 폰을 쥔 동안은 세우지도 쥐지도 않는다.
         *         그때 세워 두면, 끈 뒤 그 조종자가 플레이어에게 폰을 돌려줄 때 `isStale` 이 맞은 것으로 보아 AI 가 `reset` 까지 남는다.
         */
        template <typename TSpawn>
        AIControllerComponent* sync( GameObjectManager& manager, PawnComponent& pawn, bool bAutoPlay, TSpawn&& spawn )
        {
            if ( bAutoPlay == false )
            {
                release( manager, pawn );
                return nullptr;
            }
            if ( canPossess( manager, pawn ) == false )
                return findController( manager ); // 이 칸의 AI 가 이미 쥐었거나 남이 쥐었다
            AIControllerComponent* const pController = ensureController( manager, spawn );
            if ( pController != nullptr )
                possess( pawn, *pController );
            return pController;
        }

        /** @brief 디렉터가 스폰한 것을 모두 걷었습니다. 핸들과 거절 표시를 비우고, 다음 `sync` 가 다시 세운다. */
        void reset();

    private:
        /** @brief @p pawn 을 지금 이 칸의 AI 조종자가 쥐었으면 true 입니다. 감시 값(`*.ControllerType`)은 `ControlSystem::findControllerType` 를 읽는다. */
        [[nodiscard]] bool     isDriving( const GameObjectManager& manager, const PawnComponent& pawn ) const;
        AIControllerComponent* findController( GameObjectManager& manager ) const;
        AIControllerComponent* acceptSpawned( GameObjectManager& manager, GameObject* pSpawned );
        /** @brief 폰이 비었거나 플레이어 조종자가 쥐었을 때만 자동 플레이가 가져갑니다. 컷신 · 재생 · 다른 AI 가 쥔 폰은 놓을 때까지 기다린다. */
        [[nodiscard]] static bool canPossess( const GameObjectManager& manager, const PawnComponent& pawn );
        static void               possess( PawnComponent& pawn, AIControllerComponent& controller );
        void                      release( GameObjectManager& manager, PawnComponent& pawn );

    private:
        GameObjectHandle       _controller;   ///< AI 조종자 오브젝트(디렉터가 스폰해 정리 목록에 든다)
        uint8                  _bRefused : 1; ///< 프리팹이 AI 조종자를 세우지 못했다. `reset` 까지 다시 스폰하지 않는다
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
