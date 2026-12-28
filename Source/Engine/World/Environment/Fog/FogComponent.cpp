#include "pch.h"

#include "Engine/World/Environment/Fog/FogComponent.h"

#include "Core/Math/Color.h"

#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    FogComponent::FogComponent( GameObject& owner )
        : Component{ owner }
        , _densityScale{ 1.0f }
        , _sightScale{ 1.0f }
        , _colorTint{}
    {
    }

    FogSettings FogComponent::makeSettings() const
    {
        // 적은 색은 sRGB 다. 렌더 설정(선형 RGB)으로 넘기는 이 자리에서 한 번 푼다(`Color` 의 적는 색 규칙).
        FogSettings  settings    = _settings;
        const float3 tint        = _colorTint.toLinearRGB();
        settings._color          = float3::multiply( _color.toLinearRGB(), tint );
        settings._inscatterColor = float3::multiply( _inscatterColor.toLinearRGB(), tint );
        settings._density        = _settings._density * _densityScale;
        return settings;
    }

    bool FogComponent::tryGetFog( const GameObjectManager& manager, const float3& viewPosition, FogSettings& outSettings )
    {
        outSettings = FogSettings{};
        // 물속은 컴포넌트의 값을 덮는다(균일 안개, 라이트 산란 · 볼륨 없음).
        if ( WaterBodyComponent::tryGetUnderwaterFog( manager, viewPosition, outSettings ) )
            return true;
        // 안개는 씬에 하나다(언리얼 Exponential Height Fog 와 같다) — 켜진 것이 둘이면 오류로 쓰지 않는다(등록 순서로 고르지 않는다).
        const FogComponent* pFog = manager.getComponentRegistry().findUniqueActive<FogComponent>();
        if ( pFog == nullptr )
            return false;
        outSettings = pFog->makeSettings();
        return true;
    }
} // namespace sw
