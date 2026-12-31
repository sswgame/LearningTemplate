#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/WorldDef.h"
#include "Game/Framework/Runtime/Base/Flow/WorldSubsystem.h"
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

    /** @brief `layer.set` 의 칸입니다(`layer.set(night, true)`). */
    REFLECT()
    struct LayerSetActionParams
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Data layer of the scene to switch" )
        hashed_string _layer{};
        PROPERTY( Tooltip = "Switch the layer on or off" )
        bool _bOn{ true };
    };

    namespace
    {
        /** @brief 월드 이동을 겁니다(`WorldSubsystem::requestTravel`). 서버(와 혼자 하는 게임)만 한다. 갈 수 없으면 실패라 볼륨은 발동한 것으로 치지 않는다. */
        ActionResult runWorldTravel( ActionContext& context, const WorldTravelActionParams& params )
        {
            WorldSubsystem* const pWorlds = GameplayAuthorityInfo::findServerWorld( context ) != nullptr ? GameInstanceSubsystem::findSubsystem<WorldSubsystem>() : nullptr;
            const bool            bGoing  = pWorlds != nullptr && pWorlds->requestTravel( params._world.key(), params._entrance.key() );
            return bGoing ? ActionResult::Succeeded : ActionResult::Failed;
        }

        /** @brief 대상이 선 씬의 데이터 레이어를 켜거나 끕니다(언리얼 `UDataLayerManager::SetDataLayerRuntimeState` 자리). 서버(와 혼자 하는 게임)만 한다. 씬에 없는 레이어면 오류를 남기고 실패다. */
        ActionResult runLayerSet( ActionContext& context, const LayerSetActionParams& params )
        {
            GameObjectManager* const pManager = GameplayAuthorityInfo::findServerWorld( context );
            const bool               bSet     = pManager != nullptr && pManager->getSubsystem<SceneDataLayerSubsystem>().setLayerActive( params._layer.view(), params._bOn );
            return bSet ? ActionResult::Succeeded : ActionResult::Failed;
        }
    } // namespace

    SW_GAME_ACTION( WorldTravel, "world.travel", WorldTravelActionParams, &runWorldTravel );
    SW_GAME_ACTION( LayerSet, "layer.set", LayerSetActionParams, &runLayerSet );
} // namespace sw

#include "SceneGameActions.cpp.gen.inl"
