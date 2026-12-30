#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct CoopGroupDevEntries
     * @brief `CoopGroupComponent` 의 개발 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CoopGroupDevEntries final : DevEntryExtension<CoopGroupDevEntries, CoopGroupComponent>
    {
        REFLECT_BODY();

        /** @brief 개발 명령 `coop.mark <object> <connection> <type> <target>` — 그 연결이 @p targetName 의 자리에 @p typeName(`PingType`) 표식을 세웁니다. */
        FUNCTION( DevCommand = "coop.mark", Tooltip = "Place a team mark for a connection at the named object" )
        bool markByName( int32 connectionID, const hashed_string& typeName, const hashed_string& targetName )
        {
            const GameObjectManager* const pManager = getTarget().findManager();
            const optional<PingType>       type     = EnumNameCache::tryParseEnum<PingType>( typeName.c_str() );
            const GameObject* const        pTarget  = pManager != nullptr ? pManager->findGameObjectByName( targetName ) : nullptr;
            const SceneComponent* const    pRoot    = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
            const bool                     bFound   = type.has_value() && pRoot != nullptr;
            if ( bFound == false )
                return false;
            const bool bTag = *type == PingType::Enemy && CoopGroupComponent::canTag( *pTarget );
            return getTarget().placePing( connectionID, *type, pRoot->getWorldPosition(), bTag ? pTarget->getHandle() : GameObjectHandle{} );
        }
        /** @brief 개발 명령 `coop.join <object> <connection>` — 연결 번호로 자리에 앉힙니다. */
        FUNCTION( DevCommand = "coop.join", Tooltip = "Seat a connection in the co-op group" )
        bool joinByConnectionID( int32 connectionID ) { return getTarget().join( connectionID, 0 ).has_value(); }
        FUNCTION( DevCommand = "coop.leave", Tooltip = "Free the seat of a connection" )
        void leaveByConnectionID( int32 connectionID ) { getTarget().leave( connectionID ); }
    };
} // namespace sw

#include "CoopGroupDevEntries.cpp.gen.inl"
