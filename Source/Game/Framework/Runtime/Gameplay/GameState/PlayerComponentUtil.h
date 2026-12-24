/**
 * @file PlayerComponentUtil.h
 * @brief 플레이어 상태 컴포넌트(`WalletComponent` · `InventoryComponent` · `QuestLogComponent` · `ReputationComponent`)의 찾기 · 열기입니다. 늦은 복원은 `DeferredStateRestore`.
 * @details 상태 범위 셋(언리얼 `AGameState` · `APlayerState` · 매치 상태) 가운데 플레이어 몫은 기능마다 컴포넌트 하나로 조종자 오브젝트에 함께 붙는다(Lyra 의
 *          `ULyraInventoryManagerComponent` · `ULyraQuickBarComponent` 처럼 기능마다). 디렉터는 씬 참조 `GameModeComponent::_playerState` 로 그 오브젝트를 받는다.
 *          기능이 없으면 컴포넌트가 없다 — "슬롯 0 이면 가방 없음" 같은 특수 값을 두지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /**
     * @struct PlayerComponentUtil
     * @brief 플레이어 상태 컴포넌트 찾기 · 열기입니다. 컴포넌트마다 같은 찾기를 되풀이하지 않게 형식 인자로 받는다.
     * @details - 디렉터: `GameModeComponent::requirePlayerState` 의 오브젝트에서 `requireOn` · `openOn`(`startGame`), 뒤에는 `findOnPlayerState`.
     *          - 폰: `PawnComponent::findControllerObject`(폰 → 쥔 조종자 → 그 오브젝트)의 결과에서 `getComponent<T>` — 형제 `PlayerStateComponent` 와 같은 길.
     *          - 씬 하나를 읽는 도구(감시 값 · 치트 · 디버그 HUD · 퀘스트 목표 표시): `findOpen` — 열린 것이 둘 이상이면 오류로 멈춘다(어느 플레이어인지 등록 순서로 고르지 않는다).
     *            컴포넌트는 `onRegister` 에서 레지스트리에 올라 있어야 한다.
     */
    struct SW_GAME_API PlayerComponentUtil
    {
        /** @brief 플레이어 상태 오브젝트 @p object 의 @p T 입니다. 판을 열 디렉터가 반드시 쓰는 것이라 없으면 오류를 남기고 nullptr 입니다. 열기가 없는 지갑은 이것으로 찾는다. */
        template <typename T>
        [[nodiscard]] static T* requireOn( const GameObject& object )
        {
            T* const pFound = object.getComponent<T>();
            if ( pFound == nullptr )
                SW_LOG_ERROR_ID( "PlayerComponent.Missing", "'%#' has no %# - the game cannot start", object.getName().c_str(), T::StaticType()->_name.c_str() );
            return pFound;
        }

        /** @brief 플레이어 상태 오브젝트 @p object 의 @p T 를 @p args 로 엽니다(`T::initialize`). 없거나 거절되면 오류를 남기고 nullptr 입니다. */
        template <typename T, typename... TArgs>
        [[nodiscard]] static T* openOn( const GameObject& object, const TArgs&... args )
        {
            T* const pFound = requireOn<T>( object );
            if ( pFound == nullptr )
                return nullptr;
            return pFound->initialize( args... ) != GameStateInitResult::Refused ? pFound : nullptr; // 거절한 까닭은 `initialize` 가 남겼다
        }

        /**
         * @brief 씬 @p pManager 의 열린(`isOpen`) @p T 입니다(원격 연결의 플레이어 것은 빼고). 없으면 nullptr, 둘 이상이면 오류를 남기고 nullptr 입니다.
         * @details 매니저 형식은 형식 인자로 받아 이 헤더가 오브젝트 매니저를 include 하지 않는다. 부르는 쪽은 이미 include 했다. 레지스트리를 읽어 씬을 훑지 않는다.
         */
        template <typename T, typename TManager>
        [[nodiscard]] static T* findOpen( const TManager* pManager )
        {
            if ( pManager == nullptr )
                return nullptr;
            T* pFound = nullptr;
            for ( T* pComponent : pManager->getComponentRegistry().template getAll<T>() )
            {
                if ( pComponent->isOpen() == false || pComponent->getOwner().template getComponent<RemoteControllerComponent>() != nullptr )
                    continue; // 원격 연결의 플레이어는 이 기계의 플레이어가 아니다(협동 자리가 세운 상태)
                if ( pFound != nullptr )
                {
                    SW_LOG_ERROR_ID( "PlayerComponent.SeveralOpen", "the scene has more than one open %# ('%#', '%#') - a single-player reader cannot pick one", T::StaticType()->_name.c_str(),
                                     pFound->getOwnerName().c_str(), pComponent->getOwnerName().c_str() );
                    return nullptr;
                }
                pFound = pComponent;
            }
            return pFound;
        }
    };
} // namespace sw
