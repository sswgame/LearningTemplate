#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"

#include "Core/String/Name/TagRegistry.h"

#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Object/GameObject/GameObject.h"

namespace sw
{
    TagID TargetFilter::getHiddenTag()
    {
        return TagRegistry::requireNative( "State.Hidden" );
    }

    TagID TargetFilter::getDeadTag()
    {
        return TagRegistry::requireNative( "State.Dead" );
    }

    bool TargetFilter::isSelectable( const GameObject& object )
    {
        if ( object.isActiveInHierarchy() == false )
            return false;
        const TagContainer& tags = object.getTags();
        return tags.hasTag( getHiddenTag(), TagMatch::Exact ) == false && tags.hasTag( getDeadTag(), TagMatch::Exact ) == false;
    }
} // namespace sw
