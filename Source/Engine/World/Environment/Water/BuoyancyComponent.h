/**
 * @file BuoyancyComponent.h
 * @brief 같은 오브젝트의 강체(`RigidBodyComponent`)를 물(`WaterBodyComponent`) 위에 띄웁니다. 언리얼 Water 플러그인의 BuoyancyComponent(폰툰)에 해당합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/PhysicsSettings.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class IPhysicsScene3D;
    class ScenePhysicsSubsystem;
    struct PhysicsShapeDesc3D;

    /** @brief 부력을 받는 구 하나입니다. 바디 기준 위치와 반지름으로 정합니다. */
    REFLECT()
    struct SW_API BuoyancyPontoon
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Center relative to the body origin", Units = m )
        float3 _localPosition{};
        PROPERTY( Min = 0.01, Tooltip = "Sphere radius", Units = m )
        float32 _radius{ 0.5f };

        /**
         * @brief 이 구가 잠긴 부피의 비율(0..1)입니다. 수면이 구 중심보다 @p surfaceAboveCenter 만큼 위에 있습니다(아래면 음수).
         * @details 잠긴 높이 h = clamp( surfaceAboveCenter + r, 0, 2r ) 의 구 캡 부피 πh²(3r − h) / 3 을 구 부피로 나눈 h²(3r − h) / (4r³) 이다.
         */
        float32 computeSubmergedFraction( float32 surfaceAboveCenter ) const;
        /** @brief 잠긴 비율 @p submergedFraction 인 이 구가 받는 부력의 크기(N)입니다. 물 밀도 × 중력 크기 × 잠긴 부피입니다. */
        float32 computeBuoyantForce( float32 submergedFraction, float32 waterDensity, float32 gravityMagnitude ) const;

        /** @brief 셰이프 하나에서 만드는 폰툰 수의 상한입니다. */
        static constexpr uint32 kMaxShapePontoonCount = 4;
        /**
         * @brief 배율을 먹인 셰이프 @p shape 를 덮는 폰툰을 @p outArrPontoon 에 만들고 개수를 돌려줍니다. 폰툰 부피의 합이 셰이프 부피와 같습니다(삼각형 메시는 0).
         * @details 부력(물 밀도 × g × 잠긴 부피)과 무게(재질 밀도 × g × 부피)가 같은 부피를 보아, 뜨고 가라앉기가 밀도 비로 정해진다.
         *          상자는 긴 두 축으로 4 등분, 캡슐은 위아래 둘, 구는 하나다.
         */
        static uint32 makeShapePontoons( const PhysicsShapeDesc3D& shape, BuoyancyPontoon ( &outArrPontoon )[kMaxShapePontoonCount] );
    };

    /** @brief 고정 스텝 하나에서 바디 하나에 부력 · 물 저항을 줄 때의 자리와 상수입니다(`BuoyancyPontoon::applyTo`). */
    struct WaterForceStep
    {
        IPhysicsScene3D*         _pScene{ nullptr };
        const GameObjectManager* _pManager{ nullptr };
        PhysicsBodyHandle        _body{};
        float3                   _bodyPosition{};
        quaternion               _bodyRotation{};
        float3                   _up{};                     ///< 중력 반대 방향
        float32                  _gravityMagnitude{ 0.0f }; ///< 바디의 중력 배율을 곱한 값
        float32                  _fixedDeltaTime{ 0.0f };
        float32                  _dragLimit{ 0.0f }; ///< 폰툰 하나의 저항 충격량 상한(kg)

        /** @brief 씬 · 바디의 중력과 저항 상한을 채웁니다. 중력이 0 이면 false 입니다. */
        [[nodiscard]] bool setup( const ScenePhysicsSubsystem& physics, float32 gravityFactor, size_t pontoonCount );
        /** @brief 폰툰마다 그 자리의 물을 찾아 부력 · 저항 충격량을 주고, 잠긴 폰툰 수를 돌려줍니다. @p pFlood 는 폰툰마다 잃은 부력 비율(0..1)이고, 비면 모두 0 입니다. */
        uint32 applyPontoons( const BuoyancyPontoon* pPontoon, size_t count, float32 waterDensity, float32 linearDrag, const float32* pFlood = nullptr ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @class BuoyancyComponent
     * @brief 폰툰(구)마다 그 자리의 수면 높이(`WaterBodyComponent::computeSurfaceHeight`, 파도 포함)로 부력과 물 저항을 계산해 같은 오브젝트의 동적 강체에 줍니다.
     * @details 물리 고정 스텝마다(`onPrePhysicsStep`) 폰툰 자리를 바디의 지금 자세로 옮기고, 그 (x, z) 를 덮는 물을 찾아(`findSurfaceAt`) 잠긴 비율을 구한다.
     *          부력은 중력 반대 방향, 저항은 폰툰 자리의 물에 대한 상대 속도(바디 속도 − 물 흐름 `computeFlowVelocity`) 반대 방향이며 둘 다 폰툰 자리에
     *          충격량으로 준다(기울면 바로 서는 회전이 생기고, 흐르는 물에서는 흐름을 탄다).
     *          파도 시간은 물 컴포넌트의 것이라 화면의 파도와 부력이 같은 수면을 본다. 중력은 그 씬의 물리 설정 표에서 온다.
     *          강체가 없거나 동적이 아니면 아무것도 하지 않는다. 단계는 `Joint` — 바디가 만들어진 뒤에 돈다.
     */
    REFLECT( Category = "Environment", DisplayName = "Buoyancy", Tooltip = "Floats the rigid body on the same object on water bodies" )
    class SW_API BuoyancyComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        explicit BuoyancyComponent( GameObject& owner );
        ~BuoyancyComponent() override = default;

        const vector<BuoyancyPontoon>& getPontoons() const { return _listPontoon; }
        void                           setPontoons( const vector<BuoyancyPontoon>& listPontoon ) { _listPontoon = listPontoon; }
        float32                        getWaterDensity() const { return _waterDensity; }
        void                           setWaterDensity( float32 density ) { _waterDensity = density; }
        /**
         * @brief 폰툰 @p index 가 물이 차 잃은 부력 비율(0 = 온전, 1 = 부력 없음)을 정합니다. 침수 · 침몰의 물리는 이 값 하나다(기울기와 가라앉음이 폰툰 자리에서 나온다).
         * @details 저장하지 않는 값이라 쥔 쪽(선체 손상 규칙)이 바뀔 때마다 넣는다. 범위 밖 번호는 무시한다.
         */
        void    setPontoonFlood( uint32 index, float32 ratio );
        float32 getPontoonFlood( uint32 index ) const { return index < _listFlood.size() ? _listFlood[index] : 0.0f; }
        float32 getLinearDrag() const { return _linearDrag; }
        void    setLinearDrag( float32 drag ) { _linearDrag = drag; }
        /** @brief 마지막 스텝에서 물에 조금이라도 잠긴 폰툰 수입니다. */
        FUNCTION( Watch = "Buoyancy.SubmergedPontoons", Tooltip = "Pontoons of the first buoyancy component that touched water in the last step" )
        uint32 getSubmergedPontoonCount() const { return _submergedPontoonCount; }
        /** @brief 마지막 스텝에서 폰툰 하나라도 물에 잠겼으면 true 입니다. */
        bool isInWater() const { return _submergedPontoonCount > 0; }

    protected:
        /**
         * @brief 폰툰이 힘을 거는 강체를 등록 때 한 번 찾아 핸들로 들고, 고정 스텝 PreStep 그룹에 `onPrePhysicsStep` 을 등록합니다(`registerFixedStep`).
         * @details 같은 오브젝트에 `RigidBodyComponent` 가 없으면 오류다(물리 단계마다 찾지 않는다, 언리얼 BeginPlay 의 FindComponentByClass 자리). 모듈 리로드 뒤 다시 등록되면 다시 찾는다.
         */
        void onRegister( GameObjectManager& manager ) override;
        void onPrePhysicsStep( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;

    private:
        PROPERTY( Category = "Buoyancy", DisplayName = "Pontoons", Tooltip = "Spheres that sample the water surface (body local)" )
        vector<BuoyancyPontoon> _listPontoon{ BuoyancyPontoon{} };
        PROPERTY( Category = "Buoyancy", DisplayName = "Water Density", Min = 0.0, Tooltip = "Fresh water is 1000", Meta = "Units=kg/m3" )
        float32 _waterDensity{ PhysicsMaterialDef::kWaterDensity };
        PROPERTY( Category = "Buoyancy", DisplayName = "Linear Drag", Min = 0.0, Tooltip = "Drag force per m/s of a fully submerged pontoon", Meta = "Units=N*s/m" )
        float32 _linearDrag{ 200.0f };

        PROPERTY( Transient )
        vector<float32> _listFlood; ///< 폰툰마다 잃은 부력 비율(비었으면 모두 0)
        PROPERTY( Transient )
        uint32 _submergedPontoonCount;
        /** @brief 힘을 거는 강체입니다(`onRegister` 가 찾는다). */
        PROPERTY( Transient )
        TComponentHandle<RigidBodyComponent> _rigidBody;
    };
} // namespace sw
