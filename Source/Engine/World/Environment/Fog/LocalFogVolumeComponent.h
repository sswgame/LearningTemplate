/**
 * @file LocalFogVolumeComponent.h
 * @brief 지역 안개 볼륨입니다 — 상자(OBB) 안에만 밀도를 더하는 안개(언리얼 Local Fog Volume · 유니티 HDRP Local Volumetric Fog 와 같은 자리).
 * @details 전역 안개(`FogComponent`)의 볼륨 안개(froxel)가 켜진 씬에서만 보인다 — froxel 주입(volumetric_fog.hlsl)이 칸 자리가 상자 안이면 밀도와 산란 색을 더하고,
 *          빛 · 그림자 · 시간 누적은 전역 안개와 같은 길을 탄다. 평범한 안개(볼륨을 끈 안개)는 상자를 보지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Color.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct LocalFogVolumeDrawData
     * @brief 지역 안개 볼륨 하나의 값입니다(값 타입 — 게임 스레드가 패킷에 싣고 렌더 스레드가 froxel 패스의 구조 버퍼로 올린다).
     */
    struct LocalFogVolumeDrawData
    {
        float4x4 _world{};                   ///< 상자(-0.5..0.5)의 월드 행렬. 행 1 이 높이 축(로컬 +Y)
        float4x4 _worldToLocal{};            ///< 그 역행렬
        float3   _color{ 1.0f, 1.0f, 1.0f }; ///< 산란 색(선형 RGB — 전역 안개 색과 같은 뜻)
        float32  _density{ 0.0f };           ///< 상자 바닥의 소멸 계수(1/m)
        float32  _heightFalloff{ 0.0f };     ///< 바닥에서 위로 밀도가 줄어드는 빠르기(1/m, 0 이면 상자 안이 고르다)
        float32  _height{ 1.0f };            ///< 상자의 월드 높이(m — 로컬 Y 축의 길이)
        uint8    _bSmoke{ SW_FALSE };        ///< 연막(`SmokeCloudComponent`) — 상자에 내접한 타원체이고 구멍이 걷어 낸다
    };

    /**
     * @class LocalFogVolumeComponent
     * @brief 지역 안개 볼륨 컴포넌트입니다. 컴포넌트 변환이 상자(-0.5..0.5 의 단위 상자 × 크기)이고, 밀도는 상자 바닥에서 높이 감쇠로 줄어든다(골짜기 · 동굴 입구 · 연기 웅덩이).
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Local Fog Volume", Tooltip = "Adds fog density inside its box (needs a Fog component with Volumetric on)", Meta = "Icon=Cube, Shape=Box" )
    class SW_API LocalFogVolumeComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( LocalFogVolumeComponent );

        explicit LocalFogVolumeComponent( GameObject& owner )
            : SceneComponent{ owner }
        {
        }
        ~LocalFogVolumeComponent() override = default;

        /** @brief 그리기 값을 채웁니다(게임 스레드 — 패킷 수집). */
        virtual void writeDrawData( LocalFogVolumeDrawData& outData ) const;

    private:
        PROPERTY( Category = "Fog", DisplayName = "Color", Tooltip = "Color the fog scatters (alpha unused)" )
        SRGBColor _color{ 0.8f, 0.85f, 0.9f };
        PROPERTY( Category = "Fog", DisplayName = "Density", Min = 0.0, Units = m, Tooltip = "Fog density at the bottom of the box (per metre)" )
        float32 _density{ 0.2f };
        PROPERTY( Category = "Fog", DisplayName = "Height Falloff", Min = 0.0, Tooltip = "How fast the density drops above the bottom of the box (per metre); 0 is uniform" )
        float32 _heightFalloff{ 0.0f };
    };
} // namespace sw
