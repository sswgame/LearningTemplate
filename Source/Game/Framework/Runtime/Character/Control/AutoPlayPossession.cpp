#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/AutoPlayPossession.h"

#include "Core/Log/Logger.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    AutoPlayPossession::AutoPlayPossession()
        : _controller{}
        , _bRefused{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool AutoPlayPossession::isStale( const GameObjectManager& manager, const PawnComponent* pPawn, bool bAutoPlay ) const
    {
        if ( pPawn == nullptr )
            return false;
        const bool bDriving = isDriving( manager, *pPawn );
        if ( bAutoPlay )
            return bDriving == false && _bRefused == SW_FALSE && canTake( manager, *pPawn );
        return bDriving || pPawn->isPossessed() == false;
    }

    bool AutoPlayPossession::canTake( const GameObjectManager& manager, const PawnComponent& pawn )
    {
        // 끌 때 `returnPawnToPlayer` 가 남의 조종자를 건드리지 않는 것과 짝이다. 컷신 트랙 · 다른 AI 가 쥔 폰을 켠 채 빼앗으면
        // 트랙에는 돌려줄 자리(`_returnController`)만 남고 연출이 끊긴다. 그 조종자가 폰을 놓으면 다음 플러시가 쥔다.
        const PawnControllerKind kind = ControlSystem::findControllerKind( manager, pawn );
        return kind == PawnControllerKind::None || kind == PawnControllerKind::Player;
    }

    bool AutoPlayPossession::isDriving( const GameObjectManager& manager, const PawnComponent& pawn ) const
    {
        return ControlSystem::isPawnControlledBy( manager, pawn, _controller );
    }

    void AutoPlayPossession::reset()
    {
        _controller = GameObjectHandle{};
        _bRefused   = SW_FALSE;
    }

    AIControllerComponent* AutoPlayPossession::findController( GameObjectManager& manager ) const
    {
        GameObject* const pObject = manager.resolveGameObject( _controller );
        return pObject != nullptr ? pObject->getComponent<AIControllerComponent>() : nullptr;
    }

    AIControllerComponent* AutoPlayPossession::acceptSpawned( GameObjectManager& manager, GameObject* pSpawned )
    {
        AIControllerComponent* const pController = pSpawned != nullptr ? pSpawned->getComponent<AIControllerComponent>() : nullptr;
        if ( pController != nullptr )
        {
            _controller = pSpawned->getHandle();
            return pController;
        }
        // 켜진 동안 플러시마다 다시 세우지 않게 거절을 적는다. 세운 것은 쓸 데가 없어 지운다.
        SW_LOG_ERROR_ID( "AutoPlay.ControllerPrefabInvalid", "Auto play controller '%#' has no AIControllerComponent (or the prefab did not spawn) - auto play cannot take the pawn",
                         pSpawned != nullptr ? pSpawned->getName().c_str() : "?" );
        if ( pSpawned != nullptr )
            manager.destroyGameObject( pSpawned );
        _controller = GameObjectHandle{};
        _bRefused   = SW_TRUE;
        return nullptr;
    }

    void AutoPlayPossession::take( const GameObjectManager& manager, PawnComponent& pawn, AIControllerComponent& controller )
    {
        const bool bHeld = controller.getPawn() == pawn.getHandle();
        if ( bHeld || canTake( manager, pawn ) == false )
            return;
        controller.possess( pawn );
        SW_LOG_INFO_ID( "AutoPlay.TookPawn", "Auto play controller '%#' took pawn '%#'", controller.getOwner() != nullptr ? controller.getOwner()->getName().c_str() : "?",
                        pawn.getOwner() != nullptr ? pawn.getOwner()->getName().c_str() : "?" );
    }

    void AutoPlayPossession::release( GameObjectManager& manager, PawnComponent& pawn )
    {
        // 다른 조종자(컷신 등)가 쥔 폰은 그대로 둔다(`returnPawnToPlayer`).
        if ( ControlSystem::returnPawnToPlayer( manager, pawn, _controller ) )
            SW_LOG_INFO_ID( "AutoPlay.PlayerTookPawnBack", "The player took pawn '%#' back from auto play", pawn.getOwner() != nullptr ? pawn.getOwner()->getName().c_str() : "?" );
        manager.destroyGameObject( _controller );
        _controller = GameObjectHandle{};
    }
} // namespace sw
