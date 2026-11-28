#include "pch.h"

#include "Engine/Environment/Fog/LocalFogVolumeComponent.h"

#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    LocalFogVolumeComponent::LocalFogVolumeComponent()
        : _color{ 0.8f, 0.85f, 0.9f }
        , _density{ 0.2f }
        , _heightFalloff{ 0.0f }
    {
    }

    void LocalFogVolumeComponent::writeDrawData( LocalFogVolumeDrawData& outData ) const
    {
        outData._world         = getWorldMatrix();
        outData._worldToLocal  = outData._world.invert();
        outData._color         = Color::decodeSRGB( _color ); // 적은 sRGB 색을 그리기 자료(선형)로 넘기는 자리(`Color` 의 적는 색 규칙)
        outData._density       = MathUtil::max( _density, 0.0f );
        outData._heightFalloff = MathUtil::max( _heightFalloff, 0.0f );
        // 높이 축은 행 1 이다(행벡터 규약 — 로컬 +Y 가 월드에서 이 길이).
        outData._height = float3{ outData._world._21, outData._world._22, outData._world._23 }.getLength();
    }
} // namespace sw
