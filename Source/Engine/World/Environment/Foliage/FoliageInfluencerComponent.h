/**
 * @file FoliageInfluencerComponent.h
 * @brief 풀을 눕히는 구입니다. 캐릭터나 탈것에 붙이면 지나가는 위치의 풀이 바깥으로 휩니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Rendering/Graphics/Material/MaterialGlobals.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class FoliageInfluencerComponent
     * @brief 오너 위치의 구 하나입니다. 씬이 프레임에 한 번 카메라에 가까운 것부터 `MaterialGlobals::kFoliageInfluencerCount` 개를 전역 머티리얼 값에 싣습니다.
     */
    REFLECT( Category = "Environment", DisplayName = "Foliage Influencer", Tooltip = "Sphere that bends foliage away (characters, vehicles)" )
    class SW_API FoliageInfluencerComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( FoliageInfluencerComponent );

        explicit FoliageInfluencerComponent( GameObject& owner )
            : SceneComponent{ owner }
        {
        }
        ~FoliageInfluencerComponent() override = default;

        float32 getRadius() const { return _radius; }
        void    setRadius( float32 radius ) { _radius = radius; }

        /**
         * @brief @p manager 의 구 가운데 @p viewPosition 에 가까운 것부터 넷을 (중심 xyz, 반지름 w) 로 채웁니다. 빈 슬롯은 반지름 0 입니다.
         * @return 채운 수를 반환합니다.
         */
        static uint32 collectNearest( const GameObjectManager& manager, const float3& viewPosition, float4 ( &outArrSphere )[MaterialGlobals::kFoliageInfluencerCount] );

    private:
        PROPERTY( Category = "Foliage", DisplayName = "Radius", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _radius{ 1.0f };
    };
} // namespace sw
