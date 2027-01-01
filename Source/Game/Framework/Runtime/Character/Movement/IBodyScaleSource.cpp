#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/IBodyScaleSource.h"

#include "Core/Container/vector.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    float32 IBodyScaleSource::read( const GameObject& owner )
    {
        small_vector<IBodyScaleSource*, 2> listSource;
        owner.findInterfaces<IBodyScaleSource>( listSource );
        float32 scale = 1.0f;
        for ( const IBodyScaleSource* pSource : listSource )
        {
            scale *= pSource->getBodyScale();
        }
        return scale;
    }
} // namespace sw
