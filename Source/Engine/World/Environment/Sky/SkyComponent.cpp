#include "pch.h"

#include "Engine/World/Environment/Sky/SkyComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/Color.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeAsset.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "sw/config/ScriptReadMembers/SkyComponent.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

namespace sw
{
    SkyComponent::SkyComponent( GameObject& owner )
        : Component{ owner }
        , _intensityScale{ 1.0f }
        , _colorTint{}
        , _pAtmosphereTables{}
    {
    }

    void SkyComponent::setHdriTexture( string_view path )
    {
        _hdriTexture = path;
    }

    SkyGradient SkyComponent::makeGradient() const
    {
        // 적은 색은 sRGB 다. 렌더 설정(선형 RGB)으로 넘기는 이 자리에서 한 번 푼다(`Color` 의 적는 색 규칙).
        SkyGradient gradient;
        gradient._zenithColor     = _zenithColor.toLinearRGB();
        gradient._horizonColor    = _horizonColor.toLinearRGB();
        gradient._groundColor     = _groundColor.toLinearRGB();
        gradient._intensity       = _intensity * _intensityScale;
        gradient._horizonExponent = _horizonExponent;
        gradient._mode            = _mode;
        gradient._hdriRotation    = _hdriRotation.radians();
        if ( _mode == SkyMode::Gradient )
        {
            const float3 tint      = _colorTint.toLinearRGB();
            gradient._zenithColor  = float3::multiply( gradient._zenithColor, tint );
            gradient._horizonColor = float3::multiply( gradient._horizonColor, tint );
            gradient._groundColor  = float3::multiply( gradient._groundColor, tint );
        }
        if ( _mode == SkyMode::Hdri )
        {
            gradient._hdriTexture     = hashed_string( _hdriTexture.c_str() );
            gradient._hdriRadianceMap = _hdriRadianceMap.getKey();
            // 칸 수가 틀리면 간접 조명을 지어내지 않는다 — 계수는 0 이고 하늘 그림만 나온다.
            if ( _listHdriAmbient.size() == SH9Color::kCoefficientCount )
                Memory::copy( gradient._hdriAmbient._arrCoefficient, _listHdriAmbient.data(), sizeof( gradient._hdriAmbient._arrCoefficient ) );
            else
                SW_LOG_ERROR_ONCE_ID( "Sky.HdriAmbientCount", "HDRI sky needs %# ambient SH coefficients (got %#) - probes get no sky light", SH9Color::kCoefficientCount, static_cast<uint32>( _listHdriAmbient.size() ) );
        }

        gradient._atmosphere    = _atmosphere;
        gradient._clouds        = _clouds;
        gradient._clouds._color = _cloudColor.toLinearRGB();

        gradient._pAtmosphereTables = _pAtmosphereTables;
        gradient.prepareAtmosphereTables();
        _pAtmosphereTables = gradient._pAtmosphereTables;
        return gradient;
    }

    bool SkyComponent::tryGetSky( const GameObjectManager& manager, SkyGradient& outGradient )
    {
        outGradient = SkyGradient{};
        // 하늘은 씬에 하나다(언리얼 Sky Atmosphere 와 같다) — 켜진 것이 둘이면 오류로 쓰지 않는다(등록 순서로 고르지 않는다).
        if ( const SkyComponent* pSky = manager.getComponentRegistry().findUniqueActive<SkyComponent>() )
        {
            outGradient           = pSky->makeGradient();
            outGradient._sourceID = pSky->getComponentID();
            // 대기 모드의 해는 씬의 주광(가장 밝은 활성 방향광)이다. 없으면 해 색 0 — 하늘이 어둡다. 구름도 같은 해로 빛을 받는다.
            if ( const DirectionalLightComponent* const pDirectional = DirectionalLightComponent::findActive( &manager ) )
            {
                const float3 sunColor = pDirectional->getLinearColor();
                const bool   bTintSun = outGradient._mode == SkyMode::Atmosphere; // 산란 전체가 해 색에 비례한다 — 색조를 여기서 곱한다
                outGradient.setSun( pDirectional->getLightDirection(), bTintSun ? float3::multiply( sunColor, pSky->_colorTint.toLinearRGB() ) : sunColor );
            }
            return true;
        }
        return false;
    }
} // namespace sw
