/**
 * @file TagProximity.h
 * @brief 판 규칙이 쓰는 "태그를 가진 오브젝트가 가까이에 있나" 판정입니다(숨바꼭질 · 점령 거점 · 호위 화물).
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"

namespace sw
{
    /** @brief 수평 거리로 가까움을 봅니다. 씬 컴포넌트가 없는 오브젝트는 어디에도 가깝지 않습니다. */
    struct TagProximity
    {
        /** @brief 두 오브젝트의 수평 거리가 @p radius 안이면 true 입니다. */
        static bool isWithin( const GameObject& from, const GameObject& to, float32 radius )
        {
            const SceneComponent* pFrom = from.getPrimarySceneComponent();
            const SceneComponent* pTo   = to.getPrimarySceneComponent();
            if ( pFrom == nullptr || pTo == nullptr )
                return false;
            float3 offset = pTo->getWorldPosition() - pFrom->getWorldPosition();
            offset._y     = 0.0f;
            return offset.getLength() <= radius;
        }

        /** @brief @p tags 를 가진 켜진 오브젝트 가운데 @p center(자신은 뺀다)에서 @p radius 안의 것을 @p outListObject 에 담습니다. 쓰러진 것은 세지 않습니다. */
        static void collectWithin( const GameObjectManager& manager, const TagContainer& tags, const GameObject& center, float32 radius, vector<GameObject*>& outListObject )
        {
            manager.getTagIndex().findObjectsWithTags( tags, outListObject );
            VectorUtil::removeIf( outListObject, [&center, radius]( const GameObject* pObject )
            {
                const bool bDown      = pObject->getTags().hasTag( TargetFilter::getDeadTag(), TagMatch::Exact );
                const bool bSelfOrOff = pObject->getObjectID() == center.getObjectID() || pObject->isActiveInHierarchy() == false || bDown;
                return bSelfOrOff || isWithin( center, *pObject, radius ) == false;
            } );
        }
    };
} // namespace sw
