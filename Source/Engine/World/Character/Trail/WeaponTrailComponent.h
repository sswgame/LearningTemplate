/**
 * @file WeaponTrailComponent.h
 * @brief 칼 궤적 — 칼날 양 끝(밑동 · 끝) 표본을 이어 띠 메시로 그리고 수명대로 줄여 없앱니다.
 * @details 표본은 판정과 같은 값이다: `HitWindow` 알림이 쓸기에 쓴 칼날(`socketA` → `socketB`)을 `addSample` 로 넘긴다. 언리얼 AnimNotifyState Trail · 유니티 TrailRenderer 자리이며,
 *          판정 구간을 그대로 쓰므로 그려진 궤적과 맞는 범위가 어긋나지 않는다. 띠는 임시 오브젝트의 동적 메시(월드 공간 정점, 고정 정점 수, 양면)이고,
 *          나이가 든 표본은 밑동이 끝으로 모여 가늘어진다(머티리얼의 정점 알파에 기대지 않는다). 색은 인스턴스 값(`setCustomData` 0 번)이다.
 *          정점은 CPU 가 만든다 — 궤적 하나가 기본 276 · 최대 756 정점이라 컴퓨트 디스패치와 배리어가 계산보다 비싸다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Material;
    class Mesh;

    /** @brief 궤적 표본 하나입니다(월드 공간). */
    struct WeaponTrailSample
    {
        float3  _base{};
        float3  _tip{};
        float32 _age{ 0.0f };
    };

    /** @class WeaponTrailComponent @brief 칼 궤적 띠입니다. 파일 머리말 참고. */
    REFLECT( Category = "Animation", DisplayName = "Weapon Trail", Tooltip = "Draws a fading ribbon along the blade of the hit window notifies of this object" )
    class SW_API WeaponTrailComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( WeaponTrailComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        /** @brief 표본 수의 범위입니다. 띠의 정점 수는 `(표본 - 1) * kVerticesPerSegment` 로 고정입니다. */
        static constexpr uint32 kMinSampleCount     = 2;
        static constexpr uint32 kMaxSampleCount     = 64;
        static constexpr uint32 kVerticesPerSegment = 12;

        explicit WeaponTrailComponent( GameObject& owner );
        ~WeaponTrailComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 지금 칼날(밑동 @p base → 끝 @p tip, 월드)을 표본으로 더합니다. 가득 차면 가장 오래된 것을 버립니다. */
        void addSample( const float3& base, const float3& tip );

    private:
        uint32 computeMaxSampleCount() const;
        /** @brief 띠 오브젝트의 메시를 지금 표본으로 다시 씁니다(틱 뒤 게임 스레드). */
        void rebuildMesh();
        /** @brief 표본을 @p deltaSeconds 만큼 늙히고 수명이 다한 것을 버립니다. */
        void advanceSamples( float32 deltaSeconds );
        /**
         * @brief 표본 띠를 삼각형 목록(양면, 정점 `(maxSampleCount - 1) * kVerticesPerSegment` 개)으로 만듭니다. 표본이 모자란 칸은 마지막 끝점에 접습니다.
         * @return 표본이 둘 미만이면 false 입니다(그릴 띠가 없다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool rebuildVertices( const vector<WeaponTrailSample>& listSample, uint32 maxSampleCount, float32 lifetime, vector<MeshVertex>& outListVertex );

    private:
        PROPERTY( Category = "Trail", DisplayName = "Material", Required, Tooltip = "Translucent material that reads instance custom data 0 as its colour" )
        AssetRef<Material> _materialPath;
        PROPERTY( Category = "Trail", DisplayName = "Color", Tooltip = "Tint and alpha" )
        SRGBColor _color{ 0.8f, 0.9f, 1.0f, 0.6f };
        PROPERTY( Category = "Trail", DisplayName = "Lifetime", Min = 0.02, Tooltip = "Time a blade sample stays in the ribbon", Units = s )
        Duration _lifetime{ Duration::fromMilliseconds( 200 ) };
        PROPERTY( Category = "Trail", DisplayName = "Max Samples", Min = 2, Max = 64, Tooltip = "Blade samples kept at once" )
        uint32 _maxSamples{ 24 };
        PROPERTY( NoSave, ReadOnly, Watch = "WeaponTrail.SampleCount", Tooltip = "Blade samples the first weapon trail has received so far" )
        uint32 _sampleTotal{ 0 };
        PROPERTY( NoSave )
        vector<WeaponTrailSample> _listSample;
        PROPERTY( NoSave )
        vector<MeshVertex> _listVertex; ///< 띠를 다시 짓는 작업 목록. 그리는 동안 프레임마다 다시 채운다
        PROPERTY( NoSave )
        GameObjectHandle _trailObject;
        PROPERTY( NoSave )
        shared_ptr<Mesh> _mesh;
        PROPERTY( NoSave )
        uint8                  _bShown   : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
