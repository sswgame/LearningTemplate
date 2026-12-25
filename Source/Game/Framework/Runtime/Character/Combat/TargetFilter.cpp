#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"

#include "Core/String/Name/TagRegistry.h"

#include "Engine/World/Link/SceneLinkSubsystem.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    TagID TargetFilter::getHiddenTag()
    {
        static constexpr HashedNameLiteral kName{ "State.Hidden" };
        return TagRegistry::requireNative( kName );
    }

    TagID TargetFilter::getDeadTag()
    {
        static constexpr HashedNameLiteral kName{ "State.Dead" };
        return TagRegistry::requireNative( kName );
    }

    bool TargetFilter::isSelectable( const GameObject& object )
    {
        if ( object.isActiveInHierarchy() == false )
            return false;
        const TagContainer& tags = object.getTags();
        return tags.hasTag( getHiddenTag(), TagMatch::Exact ) == false && tags.hasTag( getDeadTag(), TagMatch::Exact ) == false;
    }

    bool TargetFilter::isSelectableBy( const GameObject& seeker, const GameObject& target )
    {
        const GameObjectManager* const pManager = seeker.getManager();
        return isSelectable( target ) && pManager != nullptr && pManager->getSubsystem<SceneLinkSubsystem>().areInSameWorld( seeker, target );
    }
} // namespace sw
