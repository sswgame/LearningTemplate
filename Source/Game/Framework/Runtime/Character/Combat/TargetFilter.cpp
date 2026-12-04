#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"

#include "Engine/Object/GameObject/GameObject.h"

namespace sw
{
    bool TargetFilter::isSelectable( const GameObject& object )
    {
        return object.isActiveInHierarchy() && object.hasTag( getHiddenTag(), TagMatch::Exact ) == false && object.hasTag( getDeadTag(), TagMatch::Exact ) == false;
    }
} // namespace sw
