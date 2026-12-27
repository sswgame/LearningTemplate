#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceStampDef.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `-gv_stressTestSurfaceTrailWalkers=N`: 표면 도장 부하(`SurfaceTrailLoadComponent`)에서 자국을 남기며 걷는 것의 수입니다. */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestSurfaceTrailWalkers, 0, "표면 도장 부하에서 프레임마다 띠 도장 하나를 찍는 걷는 것의 수 (0=사용 안 함)", 0, MathUtil::kMaxInt32 );

    /**
     * @class SurfaceTrailLoadComponent
     * @brief 걷는 것 N 개(`-gv_stressTestSurfaceTrailWalkers`)가 프레임마다 띠 도장 하나씩을 표면 변형 층에 찍게 합니다(부하 시나리오 `load/surface_stamps`).
     * @details 오브젝트를 만들지 않고 자리만 계산해 `SurfaceDeformSubsystem::applySegmentStamp` 를 부른다 — 재는 것은 도장(격자 칸 쓰기 · 바뀐 칸 올리기)의 비용이다.
     *          걷는 것마다 격자 칸 가운데를 중심으로 원을 돈다. 찍기는 틱 뒤 게임 스레드에서 한다(씬 서브시스템은 병렬 틱에서 부르지 않는다).
     *          도장을 컴퓨트로 옮길지는 이 시나리오의 `GT.Scene.service.SurfaceDeformSubsystem` · `GT.SurfaceDeform.stampTrails` 값으로 정한다(docs/NEXT.md 컴퓨트 셰이더 후보).
     */
    REFLECT()
    class SurfaceTrailLoadComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit SurfaceTrailLoadComponent( GameObject& owner );
        ~SurfaceTrailLoadComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        /** @brief 걷는 것마다 지난 자리 → 이번 자리를 띠로 찍습니다(틱 밖에서 돈다). */
        void markWalkerTrail( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Load", Min = 0.0, Units = m, Tooltip = "Half size of the square the walkers are laid out in, centred on this object" )
        float32 _fieldHalfExtent{ 8.0f };
        PROPERTY( Category = "Load", Min = 0.0, Units = m, Tooltip = "Radius of the circle each walker walks" )
        float32 _walkRadius{ 0.3f };
        PROPERTY( Category = "Load", Min = 0.0, Units = "m/s", Tooltip = "Walking speed along the circle" )
        float32 _walkSpeed{ 1.5f };
        PROPERTY( Category = "Load", DisplayName = "Trail", Tooltip = "Surface deform band every walker leaves" )
        SurfaceStampDef _trail{};

        PROPERTY( Transient )
        float32 _walkedDistance{ 0.0f };
        PROPERTY( Transient )
        float32 _markedDistance{ 0.0f };
    };

    SurfaceTrailLoadComponent::SurfaceTrailLoadComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void SurfaceTrailLoadComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _walkedDistance += _walkSpeed * context.getDeltaTime().count();
        const bool bMoved = gv_stressTestSurfaceTrailWalkers > 0 && _walkedDistance > _markedDistance;
        if ( bMoved == false )
            return;
        // 변형 층은 씬 서브시스템이다 — 틱 뒤에 찍는다.
        context.deferPostTickOnComponent( *this, []( SurfaceTrailLoadComponent& self, GameObjectManager& manager )
        { self.markWalkerTrail( manager ); } );
    }

    void SurfaceTrailLoadComponent::markWalkerTrail( GameObjectManager& manager )
    {
        SW_PROFILE_SCOPE( "GT.SurfaceDeform.stampTrails" );
        const SceneComponent* pScene      = getOwner().getPrimarySceneComponent();
        const float3          center      = pScene != nullptr ? pScene->getWorldPosition() : float3{};
        const uint32          walkerCount = static_cast<uint32>( static_cast<int32>( gv_stressTestSurfaceTrailWalkers ) );
        // 반폭 `_fieldHalfExtent` 상자를 한 변 ceil(sqrt(N)) 칸으로 나눠 칸 가운데에 세운다.
        const uint32            columns   = MathUtil::max( MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( MathUtil::sqrt( static_cast<float32>( walkerCount ) ) ) ), 1u );
        const float32           spacing   = ( 2.0f * _fieldHalfExtent ) / static_cast<float32>( columns );
        SurfaceDeformSubsystem& deform    = manager.getSubsystem<SurfaceDeformSubsystem>();
        const float32           fromAngle = _walkRadius > 0.0f ? _markedDistance / _walkRadius : 0.0f;
        const float32           toAngle   = _walkRadius > 0.0f ? _walkedDistance / _walkRadius : 0.0f;
        for ( uint32 index = 0; index < walkerCount; ++index )
        {
            const uint32  row   = index / columns;
            const float32 cellX = static_cast<float32>( index % columns ) + 0.5f;
            const float32 cellZ = static_cast<float32>( row ) + 0.5f;
            const float3  home  = center + float3{ cellX * spacing - _fieldHalfExtent, 0.0f, cellZ * spacing - _fieldHalfExtent };
            const float32 phase = static_cast<float32>( index ); // 걷는 것마다 원 위의 다른 자리에서 시작한다
            const float3  from{ home._x + MathUtil::cos( fromAngle + phase ) * _walkRadius, home._y, home._z + MathUtil::sin( fromAngle + phase ) * _walkRadius };
            const float3  to{ home._x + MathUtil::cos( toAngle + phase ) * _walkRadius, home._y, home._z + MathUtil::sin( toAngle + phase ) * _walkRadius };
            deform.applySegmentStamp( _trail, from, to );
        }
        _markedDistance = _walkedDistance;
    }
} // namespace sw

#include "SurfaceTrailLoadComponent.cpp.gen.inl"
