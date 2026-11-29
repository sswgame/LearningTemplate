#include "pch.h"

#include "Engine/Environment/Fog/FogComponent.h"

#include "Core/Math/Color.h"

#include "Engine/Environment/Water/WaterBodyComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    FogComponent::FogComponent()
        : _color{ 0.50f, 0.60f, 0.70f }
        , _inscatterColor{ 1.0f, 0.9f, 0.7f }
        , _densityScale{ 1.0f }
    {
    }

    FogSettings FogComponent::makeSettings() const
    {
        // 적은 색은 sRGB 다. 렌더 설정(선형 RGB)으로 넘기는 이 자리에서 한 번 푼다(`Color` 의 적는 색 규칙).
        FogSettings settings     = _settings;
        settings._color          = Color::decodeSRGB( _color );
        settings._inscatterColor = Color::decodeSRGB( _inscatterColor );
        settings._density        = _settings._density * _densityScale;
        return settings;
    }

    bool FogComponent::findFog( const GameObjectManager& manager, const float3& viewPosition, FogSettings& outSettings )
    {
        outSettings = FogSettings{};
        // 물속은 컴포넌트의 값을 덮는다: 높이와 무관한 균일 안개이고(감쇠 0) 라이트 산란 · 볼륨은 없다. 시작 거리 0, 불투명도 상한 1 이다.
        UnderwaterFogValues underwater;
        if ( WaterBodyComponent::findUnderwaterFog( manager, viewPosition, underwater ) )
        {
            outSettings._color         = float3{ underwater._color._x, underwater._color._y, underwater._color._z };
            outSettings._density       = underwater._density;
            outSettings._heightFalloff = 0.0f;
            outSettings._bUnderwater   = true;
            return true;
        }
        // 안개는 씬에 하나다(언리얼 Exponential Height Fog 와 같다) — 켜진 것이 둘이면 오류로 쓰지 않는다(등록 순서로 고르지 않는다).
        const FogComponent* pFog = manager.getComponentRegistry().findUnique<FogComponent>( []( const FogComponent& fog )
        { return fog.isPendingDestroy() == false && fog.isActive(); } );
        if ( pFog == nullptr )
            return false;
        outSettings = pFog->makeSettings();
        return true;
    }
} // namespace sw
