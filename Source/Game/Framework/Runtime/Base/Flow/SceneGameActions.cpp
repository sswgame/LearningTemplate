#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Flow/WorldDef.h"
#include "Game/Framework/Runtime/Base/Flow/WorldSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/WorldTransitionDef.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `world.travel` 의 칸입니다(`world.travel(mine, gate)`). */
    REFLECT()
    struct WorldTravelActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "World to travel to (an id in *.worlds.xml)" )
        CatalogKey<WorldDef> _world{};
        PROPERTY( Tooltip = "Entrance of that world to stand at - empty keeps the player where the scene puts them" )
        CatalogKey<WorldEntranceDef> _entrance{};
    };

    /** @brief `world.transition` 의 칸입니다(`world.transition(to_mine)`). */
    REFLECT()
    struct WorldTransitionActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Transition to take (an id of a Transition line in *.worlds.xml)" )
        CatalogKey<WorldTransitionDef> _transition{};
    };

    /** @brief `layer.set` 의 칸입니다(`layer.set(night, true)`). */
    REFLECT()
    struct LayerSetActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Data layer of the scene to switch" )
        hashed_string _layer{};
        PROPERTY( Tooltip = "Switch the layer on or off" )
        bool _bOn{ true };
    };

    namespace
    {
        /** @brief 대상이 가는 월드 이동을 겁니다(`WorldSubsystem::requestTravel`). 서버(와 혼자 하는 게임)만 한다. 갈 수 없으면 실패라 볼륨은 발동한 것으로 치지 않는다. */
        ActionResult runWorldTravel( ActionContext& context, const WorldTravelActionParams& params )
        {
            GameObject* const     pTarget = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server );
            WorldSubsystem* const pWorlds = pTarget != nullptr ? GameInstanceSubsystem::findSubsystem<WorldSubsystem>() : nullptr;
            const bool            bGoing  = pWorlds != nullptr && pWorlds->requestTravel( params._world.key(), params._entrance.key(), pTarget );
            return bGoing ? ActionResult::Succeeded : ActionResult::Failed;
        }

        /** @brief 대상이 가는 월드 전환을 겁니다(`WorldSubsystem::requestTransition`). `world.travel` 과 같은 규칙이다. */
        ActionResult runWorldTransition( ActionContext& context, const WorldTransitionActionParams& params )
        {
            GameObject* const     pTarget = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server );
            WorldSubsystem* const pWorlds = pTarget != nullptr ? GameInstanceSubsystem::findSubsystem<WorldSubsystem>() : nullptr;
            const bool            bGoing  = pWorlds != nullptr && pWorlds->requestTransition( params._transition.key(), pTarget );
            return bGoing ? ActionResult::Succeeded : ActionResult::Failed;
        }

        /** @brief 게임의 판을 끝냅니다(`WorldSubsystem::endRun`). 서버(와 혼자 하는 게임)만 한다. 끝낼 수 없는 때면 까닭을 남기고 실패다. */
        ActionResult runRunEnd( ActionContext& context, const EmptyParams& /*params*/ )
        {
            WorldSubsystem* const pWorlds = GameplayAuthorityInfo::findServerWorld( context ) != nullptr ? GameInstanceSubsystem::findSubsystem<WorldSubsystem>() : nullptr;
            const bool            bEnded  = pWorlds != nullptr && pWorlds->endRun();
            return bEnded ? ActionResult::Succeeded : ActionResult::Failed;
        }

        /**
         * @brief 대상이 선 씬의 데이터 레이어를 켜거나 끕니다(언리얼 `UDataLayerManager::SetDataLayerRuntimeState` 자리). 씬에 없는 레이어면 오류를 남기고 실패다.
         * @details 켜진 레이어는 복제되지 않는다(언리얼은 `AWorldDataLayers` 가 복제한다) — 넷 세션에서 서버만 켜면 클라이언트에 없는 바닥에 선다. 씬을 바꾸는 월드 이동과 같이 세션이 열렸으면 오류를 남기고 거절한다.
         */
        ActionResult runLayerSet( ActionContext& context, const LayerSetActionParams& params )
        {
            const NetSessionSubsystem* const pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
            if ( pNetSession != nullptr && pNetSession->isActive() )
            {
                SW_LOG_ERROR_ID( "SceneGameActions.LayerSetInNetSession", "layer.set( %# ) 을 거절합니다 - 넷 세션이 열렸는데 켜진 데이터 레이어는 복제되지 않아 피어마다 씬이 갈립니다", params._layer.c_str() );
                return ActionResult::Failed;
            }
            GameObjectManager* const pManager = GameplayAuthorityInfo::findServerWorld( context );
            const bool               bSet     = pManager != nullptr && pManager->getSubsystem<SceneDataLayerSubsystem>().setLayerActive( params._layer.view(), params._bOn );
            return bSet ? ActionResult::Succeeded : ActionResult::Failed;
        }
    } // namespace

    SW_GAME_ACTION( WorldTravel, "world.travel", WorldTravelActionParams, &runWorldTravel );
    SW_GAME_ACTION( WorldTransition, "world.transition", WorldTransitionActionParams, &runWorldTransition );
    SW_GAME_ACTION( RunEnd, "run.end", EmptyParams, &runRunEnd );
    SW_GAME_ACTION( LayerSet, "layer.set", LayerSetActionParams, &runLayerSet );
} // namespace sw

#include "SceneGameActions.cpp.gen.inl"
