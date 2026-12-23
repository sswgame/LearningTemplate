/**
 * @file SmokeCloudComponent.h
 * @brief 연막 구름입니다 — 신관 뒤 피어올라 시야를 막고, 총알 · 폭발 · 휘두름 · 차량이 낸 구멍(`SmokeHole`)으로 잠시 걷히는 지역 안개 볼륨.
 * @details 그리기(froxel, volumetric_fog.hlsl)와 AI 시야 · 조준(`computeTransmittance`)이 같은 타원체와 같은 구멍 목록 · 같은 감쇠 식을 읽는다 — 화면에 보이는 구멍으로만 보인다.
 *          시간(나이 · 구멍 · 바람 표류)은 `SmokeSubsystem` 이 게임 스레드에서 틱 밖에 흘린다. 병렬 틱의 질의(AI · 터렛)는 읽기만 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Environment/Fog/LocalFogVolumeComponent.h"
#include "Engine/World/Physics/Smoke/SmokeHole.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
} // namespace sw

namespace sw
{
    /**
     * @class SmokeCloudComponent
     * @brief 연막 구름 컴포넌트입니다(CS2 의 총 · 수류탄으로 걷히는 연막 + 게임 시야 차단). 컴포넌트 변환의 상자에 내접한 타원체가 다 핀 크기입니다.
     * @details 밀도 · 색은 바탕(`LocalFogVolumeComponent`)의 값이고, 전역 안개의 볼륨이 켜진 씬에서 보인다. 시야 차단(`computeTransmittance`)은 그리기와 상관없이 돈다.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Smoke Cloud", Tooltip = "A smoke screen that grows, blocks AI sight and is punched open by bullets and blasts", Meta = "Icon=Cube" )
    class SW_API SmokeCloudComponent : public LocalFogVolumeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SmokeCloudComponent );

        /** @brief 구름 하나가 드는 구멍의 상한입니다. 넘으면 오래된 것부터 버린다. */
        static constexpr uint32 kMaxHoleCount = 32;
        /** @brief 투과율이 이보다 낮으면 가려서 보지 · 겨누지 못합니다(AI 감각의 기본값, 포탑). */
        static constexpr float32 kBlockingTransmittance = 0.1f;

        explicit SmokeCloudComponent( GameObject& owner );
        ~SmokeCloudComponent() override = default;

        /** @brief 다 핀 크기에 성장 · 소멸 · 표류를 입힌 그리기 값입니다. 시야 질의도 이 값을 읽는다. */
        void writeDrawData( LocalFogVolumeDrawData& outData ) const override;

        /** @brief 시간을 흘립니다(`SmokeSubsystem`, 게임 스레드). */
        void advance( float32 deltaTime, const float3& windVelocity );
        /** @brief 구멍을 더합니다. 다 핀 구름의 경계에 닿지 않으면 버립니다(`SmokeSubsystem`, 게임 스레드). */
        void addHole( const SmokeHole& hole );
        /** @brief 신관 · 성장 · 지속 · 소멸 시간을 정합니다(코드로 만드는 연막). @p lifeTime 0 은 사라지지 않는다. */
        void setTiming( float32 fuseTime, float32 growTime, float32 lifeTime, float32 fadeTime );

        const vector<SmokeHole>& getHoles() const { return _listHole; }
        /** @brief 지금 살아 있는 구멍 수입니다(자동화 시나리오 감시 값). */
        FUNCTION( Watch = "Smoke.HoleCount", Tooltip = "Holes currently punched in the smoke cloud" )
        uint32 getHoleCount() const { return static_cast<uint32>( _listHole.size() ); }

        /**
         * @brief @p from 에서 @p to 까지의 선분이 모든 연막을 지나며 남는 투과율(1 = 막힘 없음)입니다. 구멍은 걷힌 만큼 밀도에서 뺀다.
         * @details 읽기만 하므로 병렬 틱에서 불러도 된다.
         */
        static float32 computeTransmittance( const GameObjectManager& manager, const float3& from, const float3& to );

    private:
        float32 computeSizeScale() const;
        float32 computeDensityScale() const;
        float32 computeDepth( const float3& from, const float3& to ) const;

    private:
        PROPERTY( Category = "Smoke", DisplayName = "Fuse Time", Min = 0.0, Units = s, Tooltip = "Delay before the smoke starts to bloom" )
        float32 _fuseTime{ 0.0f };
        PROPERTY( Category = "Smoke", DisplayName = "Grow Time", Min = 0.0, Units = s )
        float32 _growTime{ 1.5f };
        PROPERTY( Category = "Smoke", DisplayName = "Life Time", Min = 0.0, Units = s, Tooltip = "How long the smoke lasts after the fuse; 0 stays forever" )
        float32 _lifeTime{ 18.0f };
        PROPERTY( Category = "Smoke", DisplayName = "Fade Time", Min = 0.0, Units = s )
        float32 _fadeTime{ 3.0f };
        PROPERTY( Category = "Smoke", DisplayName = "Wind Drift", Min = 0.0, Max = 1.0, Tooltip = "Part of the scene wind speed that carries the cloud" )
        float32 _windDrift{ 0.1f };

        PROPERTY( RuntimeState, Units = s )
        float32 _age{ 0.0f };
        PROPERTY( RuntimeState, Units = m )
        float3 _drift{};
        PROPERTY( RuntimeState )
        vector<SmokeHole> _listHole;
    };
} // namespace sw
