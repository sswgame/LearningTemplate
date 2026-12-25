#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceStampDef.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Samples/Hub/Dev/ScenarioTest/CrowdGridLayout.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SurfaceTrailLoadComponent
     * @brief 걷는 것 N 개가 프레임마다 띠 도장 하나씩을 표면 변형 층에 찍게 합니다(부하 시나리오 `load/surface_stamps`).
     * @details 오브젝트를 만들지 않고 자리만 계산해 `SurfaceDeformSubsystem::applySegmentStamp` 를 부른다 — 재는 것은 도장(격자 칸 쓰기 · 바뀐 칸 올리기)의 비용이다.
     *          걷는 것마다 격자 칸 가운데를 중심으로 원을 돈다. 찍기는 틱 뒤 게임 스레드에서 한다(씬 서브시스템은 병렬 틱에서 부르지 않는다).
     *          도장을 컴퓨트로 옮길지는 이 시나리오의 `GT.Scene.serviceJob.SurfaceDeformSubsystem` 값으로 정한다(docs/NEXT.md 컴퓨트 셰이더 후보).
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
        PROPERTY( Category = "Load", Min = 0, Tooltip = "Walkers that leave one trail band each frame" )
        uint32 _walkerCount{ 0 };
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
        const GameObjectManager* pManager = getOwner().getManager();
        const bool               bMoved   = _walkerCount > 0 && _walkedDistance > _markedDistance;
        if ( pManager == nullptr || bMoved == false )
            return;
        pManager->executeOrDeferPostTickOnComponent( *this, []( SurfaceTrailLoadComponent& self, GameObjectManager& manager )
        { self.markWalkerTrail( manager ); } );
    }

    void SurfaceTrailLoadComponent::markWalkerTrail( GameObjectManager& manager )
    {
        const SceneComponent*   pScene = getOwner().getPrimarySceneComponent();
        const float3            center = pScene != nullptr ? pScene->getWorldPosition() : float3{};
        const CrowdGridLayout   grid( _walkerCount, _fieldHalfExtent );
        SurfaceDeformSubsystem& deform    = manager.getSubsystem<SurfaceDeformSubsystem>();
        const float32           fromAngle = _walkRadius > 0.0f ? _markedDistance / _walkRadius : 0.0f;
        const float32           toAngle   = _walkRadius > 0.0f ? _walkedDistance / _walkRadius : 0.0f;
        for ( uint32 index = 0; index < _walkerCount; ++index )
        {
            const float3  home  = center + grid.computeCellOffset( index );
            const float32 phase = static_cast<float32>( index ); // 걷는 것마다 원 위의 다른 자리에서 시작한다
            const float3  from{ home._x + MathUtil::cos( fromAngle + phase ) * _walkRadius, home._y, home._z + MathUtil::sin( fromAngle + phase ) * _walkRadius };
            const float3  to{ home._x + MathUtil::cos( toAngle + phase ) * _walkRadius, home._y, home._z + MathUtil::sin( toAngle + phase ) * _walkRadius };
            deform.applySegmentStamp( _trail, from, to );
        }
        _markedDistance = _walkedDistance;
    }
} // namespace sw

#include "SurfaceTrailLoadComponent.cpp.gen.inl"
