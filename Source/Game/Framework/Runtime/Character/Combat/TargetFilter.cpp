#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"

#include "Core/String/Name/TagRegistry.h"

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
        return object.isActiveInHierarchy() && object.hasTag( getHiddenTag(), TagMatch::Exact ) == false && object.hasTag( getDeadTag(), TagMatch::Exact ) == false;
    }
} // namespace sw
