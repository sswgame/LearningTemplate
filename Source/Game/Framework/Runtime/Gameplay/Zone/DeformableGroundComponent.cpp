#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Rig/RigCharacterInput.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/VFX/VFXEffectPoolSubsystem.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Object/Component/ITimeCatchUp.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/GroundDeformationGrid.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class DeformableGroundComponent @brief 깊은 눈 · 모래 범위입니다. `GroundDeformationGrid.h` 머리말 참고. */
    REFLECT( Category = "Environment", DisplayName = "Deep Ground", Tooltip = "Deep snow or sand box: tagged characters dig a trench and are slowed by the depth left" )
    class DeformableGroundComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( DeformableGroundComponent );

        /** @brief 한 변 칸 수의 상한입니다(상태 크기 = 칸 수 바이트). */
        static constexpr uint32 kMaxSideCellCount = 256;

        explicit DeformableGroundComponent( GameObject& owner );
        ~DeformableGroundComponent() override = default;

        void onTick( TickContext& context ) override;
        /** @brief 내려가 있던 시간만큼 다음 틱이 되메웁니다. */
        void catchUpTime( GameSeconds away ) { _pendingStep += away.count(); }

        /** @brief 지금 파인 칸 수입니다(감시 값). */
        FUNCTION( Watch = "DeepGround.CarvedCellCount", Tooltip = "Cells of the first deep ground component that are dug now" )
        uint32 countCarvedCells() const;

        /** @brief 마지막 틱에 쓴 되메움 속도(m/s, 강설 몫 포함)입니다(감시 값). */
        FUNCTION( Watch = "DeepGround.RefillSpeed", Tooltip = "Refill speed of the first deep ground component, snowfall included" )
        float32 getCurrentRefillSpeed() const { return _currentRefillSpeed; }

    private:
        /** @brief 대상마다 걷는 속도를 늦추고 지나간 칸을 팝니다(틱 뒤 게임 스레드). */
        void                  carveTargets( GameObjectManager& manager );
        GroundDeformationGrid makeGrid() const;

    private:
        PROPERTY( Category = "Deep Ground", DisplayName = "Half Extents", Tooltip = "Half size of the box on the local XZ plane (y: height in which characters count)", Units = m )
        float3 _halfExtents{ 5.0f, 2.0f, 5.0f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Depth", Min = 0.0, Max = 2.5, Units = m )
        float32 _depth{ 0.5f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Cell Size", Min = 0.05, Units = m )
        float32 _cellSize{ 0.25f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Body Radius", Min = 0.05, Tooltip = "Radius of the trench a body digs", Units = m )
        float32 _bodyRadius{ 0.35f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Carve Ratio", Min = 0.0, Max = 1.0, Tooltip = "Fraction of the depth a body digs out" )
        float32 _carveRatio{ 0.7f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Min Move Scale", Min = 0.0, Max = 1.0, Tooltip = "Walk speed factor in untouched ground of full slow depth" )
        float32 _minMoveScale{ 0.4f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Full Slow Depth", Min = 0.01, Tooltip = "Depth at which the slowdown is strongest", Units = m )
        float32 _fullSlowDepth{ 0.5f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Refill Speed", Min = 0.0, Tooltip = "How fast trenches fill back (snowfall, sliding sand)", Units = "m/s" )
        float32 _refillSpeed{ 0.005f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Snowfall Refill Speed", Min = 0.0, Tooltip = "Extra refill speed when the snow value is 1 (0 for sand)", Units = "m/s" )
        float32 _snowfallRefillSpeed{ 0.0f };
        PROPERTY( DefaultName, Category = "Deep Ground", DisplayName = "Snow Value", Tooltip = "Weather value read as snowfall strength (WeatherCatalog <Values>)" )
        hashed_string _snowValue{ "snowfall" };
        PROPERTY( Category = "Deep Ground", DisplayName = "Footprint", Tooltip = "Visual trench drawn on the surface under each body (empty: none)" )
        SurfaceStampDef _footprint{};
        PROPERTY( Category = "Deep Ground", DisplayName = "Target Tags", Required, Tooltip = "Objects with all of these tags and a character controller or a rigged body tread the ground" )
        TagContainer _targetTags{};
        PROPERTY( Category = "Deep Ground", DisplayName = "Burst Effect", Tooltip = "One-shot powder effect where a body breaks fresh snow or sand; empty for none" )
        AssetRef<VFXEffectDef> _burstEffect;
        PROPERTY( Category = "Deep Ground", DisplayName = "Burst Pool Size", Min = 1, Max = 64, Tooltip = "Copies of the burst that play at once; the oldest restarts when all play" )
        uint32 _burstPoolSize{ 8 };
        PROPERTY( Interface = ITimeCatchUp )
        TimeCatchUpPort<DeformableGroundComponent> _catchUpPort{ *this };

        PROPERTY( RuntimeState, Category = "Deep Ground", DisplayName = "Cell Depth", Tooltip = "Runtime: dug depth per cell in centimetres" )
        vector<uint8> _listCellDepth;
        PROPERTY( RuntimeState, Category = "Deep Ground", DisplayName = "Refill Carry", Tooltip = "Runtime: refill not yet applied", Units = m )
        float32 _refillCarry{ 0.0f };
        PROPERTY( NoSave )
        float32 _pendingStep{ 0.0f };
        PROPERTY( NoSave )
        vector<GameObject*> _listTagged; ///< 틱마다 태그 색인의 답을 받는 버퍼(용량 재사용)
        PROPERTY( NoSave )
        float32 _currentRefillSpeed{ 0.0f };
        PROPERTY( NoSave, ReadOnly, Watch = "DeepGround.FootSink", Tooltip = "Pressed depth under the feet of the deepest target of the first deep ground component, in metres" )
        float32 _currentFootSink{ 0.0f }; ///< 마지막 틱에 대상 발밑에 건 눌린 깊이(m, 가장 깊은 대상)
    };

    uint32 GroundDeformationGrid::findCell( float32 x, float32 z ) const
    {
        const float32 column  = x / _cellSize + static_cast<float32>( _columnCount ) * 0.5f;
        const float32 row     = z / _cellSize + static_cast<float32>( _rowCount ) * 0.5f;
        const bool    bColumn = 0.0f <= column && column < static_cast<float32>( _columnCount );
        const bool    bRow    = 0.0f <= row && row < static_cast<float32>( _rowCount );
        if ( bColumn == false || bRow == false )
            return getCellCount();
        return static_cast<uint32>( row ) * _columnCount + static_cast<uint32>( column );
    }

    GroundDeformationGrid GroundDeformationGrid::make( float32 halfX, float32 halfZ, float32 cellSize, uint32 maxSide )
    {
        const float32 width  = MathUtil::max( halfX, 0.0f ) * 2.0f;
        const float32 length = MathUtil::max( halfZ, 0.0f ) * 2.0f;
        const float32 size   = MathUtil::max( MathUtil::max( cellSize, kMinCellSize ), MathUtil::max( width, length ) / static_cast<float32>( maxSide ) );
        const uint32  column = static_cast<uint32>( MathUtil::ceil( width / size ) );
        const uint32  row    = static_cast<uint32>( MathUtil::ceil( length / size ) );
        return GroundDeformationGrid{ MathUtil::min( column, maxSide ), MathUtil::min( row, maxSide ), size };
    }

    uint8 GroundDeformationGrid::takeRefillSteps( float32& inoutCarry, float32 added )
    {
        inoutCarry = MathUtil::min( inoutCarry + MathUtil::max( added, 0.0f ), kMaxStepCount / kStepsPerMeter );
        // 곱의 반올림이 상한을 넘기지 않게 한 번 더 자른다.
        const uint8 amount = static_cast<uint8>( MathUtil::min( inoutCarry * kStepsPerMeter, kMaxStepCount ) );
        inoutCarry -= static_cast<float32>( amount ) / kStepsPerMeter;
        return amount;
    }

    uint32 GroundDeformationGrid::carve( vector<uint8>& inoutListCellDepth, float32 x, float32 z, float32 radius, uint8 carveDepth ) const
    {
        if ( inoutListCellDepth.size() != getCellCount() )
            return 0;
        uint32      brokenCount = 0;
        const int32 reach       = static_cast<int32>( MathUtil::ceil( radius / _cellSize ) );
        for ( int32 offsetZ = -reach; offsetZ <= reach; ++offsetZ )
        {
            for ( int32 offsetX = -reach; offsetX <= reach; ++offsetX )
            {
                const float32 dx = static_cast<float32>( offsetX ) * _cellSize;
                const float32 dz = static_cast<float32>( offsetZ ) * _cellSize;
                if ( float2{ dx, dz }.getLengthSquared() > radius * radius )
                    continue;
                const uint32 cell = findCell( x + dx, z + dz );
                if ( cell >= getCellCount() )
                    continue;
                brokenCount += inoutListCellDepth[cell] < carveDepth / 2 ? 1u : 0u;
                inoutListCellDepth[cell] = MathUtil::max( inoutListCellDepth[cell], carveDepth );
            }
        }
        return brokenCount;
    }

    void GroundDeformationGrid::refill( vector<uint8>& inoutListCellDepth, uint8 amount )
    {
        for ( uint8& cellDepth : inoutListCellDepth )
        {
            cellDepth = static_cast<uint8>( cellDepth > amount ? cellDepth - amount : 0 );
        }
    }

    float32 GroundDeformationGrid::computeMoveScale( float32 remaining, float32 fullDepth, float32 minScale )
    {
        if ( fullDepth <= 0.0f )
            return 1.0f;
        return 1.0f - ( 1.0f - minScale ) * MathUtil::saturate( remaining / fullDepth );
    }

    DeformableGroundComponent::DeformableGroundComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void DeformableGroundComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _pendingStep += MathUtil::max( context.getDeltaTime().count(), 0.0f );
        // 대상은 남의 오브젝트다 — 읽기 · 감속 · 도장은 틱 뒤에 한다.
        context.deferPostTickOnComponent( *this, []( DeformableGroundComponent& ground, GameObjectManager& manager )
        { ground.carveTargets( manager ); } );
    }

    uint32 DeformableGroundComponent::countCarvedCells() const
    {
        uint32 count = 0;
        for ( const uint8 cellDepth : _listCellDepth )
        {
            count += cellDepth > 0 ? 1u : 0u;
        }
        return count;
    }

    GroundDeformationGrid DeformableGroundComponent::makeGrid() const
    {
        return GroundDeformationGrid::make( _halfExtents._x, _halfExtents._z, _cellSize, kMaxSideCellCount );
    }

    void DeformableGroundComponent::carveTargets( GameObjectManager& manager )
    {
        const SceneComponent* pRoot = getOwner().getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return;
        const GroundDeformationGrid grid = makeGrid();
        if ( _listCellDepth.size() != grid.getCellCount() )
            _listCellDepth.assign( grid.getCellCount(), 0 );

        _currentRefillSpeed     = _refillSpeed + _snowfallRefillSpeed * GameStateComponent::readWeather( manager, _snowValue );
        const uint8 refillSteps = GroundDeformationGrid::takeRefillSteps( _refillCarry, _currentRefillSpeed * _pendingStep );
        _pendingStep            = 0.0f;
        _currentFootSink        = 0.0f;
        if ( refillSteps > 0 )
            GroundDeformationGrid::refill( _listCellDepth, refillSteps );

        const float4x4 worldToLocal = pRoot->getWorldMatrix().inverse();
        const uint8    carveDepth   = static_cast<uint8>( MathUtil::clamp( _depth * _carveRatio * GroundDeformationGrid::kStepsPerMeter, 0.0f, GroundDeformationGrid::kMaxStepCount ) );
        manager.getTagIndex().findObjectsWithTags( _targetTags, _listTagged );
        for ( const GameObject* pTarget : _listTagged )
        {
            // 헤치는 몸은 캐릭터 컨트롤러나 선 리그를 가진 오브젝트다(사격장 몸은 컨트롤러 없이 플레이어를 따라다닌다). 감속은 컨트롤러가 있을 때만.
            CharacterControllerComponent* pController = pTarget->getComponent<CharacterControllerComponent>();
            PoseModifierComponent*        pModifier   = pTarget->getComponent<PoseModifierComponent>();
            if ( pModifier != nullptr && pModifier->isRigReady() == false )
                pModifier = nullptr;
            const SceneComponent* pBody = pController != nullptr ? pController : ( pModifier != nullptr ? pTarget->getPrimarySceneComponent() : nullptr );
            if ( pBody == nullptr )
                continue;
            const float3 foot   = pBody->getWorldPosition();
            const float3 local  = float3::transform( foot, worldToLocal );
            const bool   bAbove = MathUtil::abs( local._y ) > _halfExtents._y;
            if ( bAbove || grid.findCell( local._x, local._z ) >= grid.getCellCount() )
                continue;
            // 가는 쪽 몸 앞의 칸을 읽는다(선 채로는 발밑).
            float3 velocity     = pController != nullptr ? pController->getVelocity() : float3{};
            velocity._y         = 0.0f;
            const float32 speed = velocity.getLength();
            float3        probe = foot;
            if ( speed > MathUtil::kCoarseEpsilon )
                probe = foot + velocity * ( ( _bodyRadius + grid._cellSize ) / speed );
            const float3  localProbe = float3::transform( probe, worldToLocal );
            const uint32  cell       = grid.findCell( localProbe._x, localProbe._z );
            const float32 carved     = cell < grid.getCellCount() ? static_cast<float32>( _listCellDepth[cell] ) / GroundDeformationGrid::kStepsPerMeter : 0.0f;
            const float32 remaining  = cell < grid.getCellCount() ? MathUtil::max( _depth - carved, 0.0f ) : 0.0f;
            if ( pController != nullptr )
                pController->applyMoveScale( GroundDeformationGrid::computeMoveScale( remaining, _fullSlowDepth, _minMoveScale ) );
            const uint32 brokenCount = grid.carve( _listCellDepth, local._x, local._z, _bodyRadius, carveDepth );
            if ( brokenCount > 0 && _burstEffect.empty() == false )
                (void)manager.getSubsystem<VFXEffectPoolSubsystem>().play( _burstEffect.getKey(), foot, _burstPoolSize ); // 전용 서버는 틀지 않는다
            if ( _footprint.isSet() )
                manager.getSubsystem<SurfaceDeformSubsystem>().stamp( _footprint, foot, 0.0f );
            if ( pModifier == nullptr )
                continue;
            // 발은 그려지는 골 바닥에 선다 — 격자에 판 깊이를 넘지 않고, 보이는 도장보다 깊지 않게(도장이 없으면 땅이 눌려 보이지 않는다).
            const float32 footCarved = static_cast<float32>( _listCellDepth[grid.findCell( local._x, local._z )] ) / GroundDeformationGrid::kStepsPerMeter;
            const float32 sink       = _footprint.isSet() ? MathUtil::min( footCarved, _footprint._depth ) : 0.0f;
            const float32 highStep   = MathUtil::saturate( remaining / _fullSlowDepth ); // 앞이 새 눈일수록 다리를 높이 든다
            pModifier->getRigInstance().getBodyInput().addGroundSink( sink, highStep );
            _currentFootSink = MathUtil::max( _currentFootSink, sink );
        }
    }
} // namespace sw

#include "DeformableGroundComponent.cpp.gen.inl"
