#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Zone/DeepGroundComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
    uint32 DeepGroundGrid::findCell( float32 x, float32 z ) const
    {
        const float32 column  = x / _cellSize + static_cast<float32>( _columnCount ) * 0.5f;
        const float32 row     = z / _cellSize + static_cast<float32>( _rowCount ) * 0.5f;
        const bool    bColumn = 0.0f <= column && column < static_cast<float32>( _columnCount );
        const bool    bRow    = 0.0f <= row && row < static_cast<float32>( _rowCount );
        if ( bColumn == false || bRow == false )
            return getCellCount();
        return static_cast<uint32>( row ) * _columnCount + static_cast<uint32>( column );
    }

    void DeepGroundGrid::carve( vector<uint8>& inoutListCellDepth, float32 x, float32 z, float32 radius, uint8 carveDepth ) const
    {
        if ( inoutListCellDepth.size() != getCellCount() )
            return;
        const int32 reach = static_cast<int32>( MathUtil::ceil( radius / _cellSize ) );
        for ( int32 offsetZ = -reach; offsetZ <= reach; ++offsetZ )
        {
            for ( int32 offsetX = -reach; offsetX <= reach; ++offsetX )
            {
                const float32 dx = static_cast<float32>( offsetX ) * _cellSize;
                const float32 dz = static_cast<float32>( offsetZ ) * _cellSize;
                if ( float2{ dx, dz }.getLengthSquared() > radius * radius )
                    continue;
                const uint32 cell = findCell( x + dx, z + dz );
                if ( cell < getCellCount() )
                    inoutListCellDepth[cell] = MathUtil::max( inoutListCellDepth[cell], carveDepth );
            }
        }
    }

    void DeepGroundGrid::refill( vector<uint8>& inoutListCellDepth, uint8 amount )
    {
        for ( uint8& cellDepth : inoutListCellDepth )
        {
            cellDepth = static_cast<uint8>( cellDepth > amount ? cellDepth - amount : 0 );
        }
    }

    float32 DeepGroundGrid::computeMoveScale( float32 remaining, float32 fullDepth, float32 minScale )
    {
        if ( fullDepth <= 0.0f )
            return 1.0f;
        return 1.0f - ( 1.0f - minScale ) * MathUtil::saturate( remaining / fullDepth );
    }

    DeepGroundComponent::DeepGroundComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void DeepGroundComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _pendingStep += MathUtil::max( context.getDeltaTime().count(), 0.0f );
        // 대상은 남의 오브젝트다 — 읽기 · 감속 · 도장은 틱 뒤에 한다.
        context.deferPostTickOnComponent( *this, []( DeepGroundComponent& ground, GameObjectManager& manager )
        { ground.carveTargets( manager ); } );
    }

    uint32 DeepGroundComponent::countCarvedCells() const
    {
        uint32 count = 0;
        for ( const uint8 cellDepth : _listCellDepth )
        {
            count += cellDepth > 0 ? 1u : 0u;
        }
        return count;
    }

    DeepGroundGrid DeepGroundComponent::makeGrid() const
    {
        const float32 cellSize = MathUtil::max( _cellSize, DeepGroundGrid::kMinCellSize );
        const uint32  columns  = static_cast<uint32>( MathUtil::ceil( ( MathUtil::max( _halfExtents._x, 0.0f ) + MathUtil::max( _halfExtents._x, 0.0f ) ) / cellSize ) );
        const uint32  rows     = static_cast<uint32>( MathUtil::ceil( ( MathUtil::max( _halfExtents._z, 0.0f ) + MathUtil::max( _halfExtents._z, 0.0f ) ) / cellSize ) );
        return DeepGroundGrid{ MathUtil::min( columns, kMaxSideCellCount ), MathUtil::min( rows, kMaxSideCellCount ), cellSize };
    }

    void DeepGroundComponent::carveTargets( GameObjectManager& manager )
    {
        const SceneComponent* pRoot = getOwner().getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return;
        const DeepGroundGrid grid = makeGrid();
        if ( _listCellDepth.size() != grid.getCellCount() )
            _listCellDepth.assign( grid.getCellCount(), 0 );

        static const hashed_string kSnowfallValueName{ "snowfall" };
        _currentRefillSpeed = _refillSpeed + _snowfallRefillSpeed * GameStateComponent::readWeather( manager, kSnowfallValueName );
        _refillCarry += _currentRefillSpeed * _pendingStep;
        _pendingStep              = 0.0f;
        const float32 refillSteps = MathUtil::min( _refillCarry * DeepGroundGrid::kStepsPerMeter, DeepGroundGrid::kMaxStepCount );
        if ( refillSteps >= 1.0f )
        {
            const uint8 amount = static_cast<uint8>( refillSteps );
            DeepGroundGrid::refill( _listCellDepth, amount );
            _refillCarry -= static_cast<float32>( amount ) / DeepGroundGrid::kStepsPerMeter;
        }

        const float4x4      worldToLocal = pRoot->getWorldMatrix().inverse();
        const uint8         carveDepth   = static_cast<uint8>( MathUtil::clamp( _depth * _carveRatio * DeepGroundGrid::kStepsPerMeter, 0.0f, DeepGroundGrid::kMaxStepCount ) );
        vector<GameObject*> listTarget;
        manager.getTagIndex().findObjectsWithTags( _targetTags, listTarget );
        for ( const GameObject* pTarget : listTarget )
        {
            CharacterControllerComponent* pController = pTarget->getComponent<CharacterControllerComponent>();
            if ( pController == nullptr )
                continue;
            const float3 foot   = pController->getWorldPosition();
            const float3 local  = float3::transform( foot, worldToLocal );
            const bool   bAbove = MathUtil::abs( local._y ) > _halfExtents._y;
            if ( bAbove || grid.findCell( local._x, local._z ) >= grid.getCellCount() )
                continue;
            // 가는 쪽 몸 앞의 칸을 읽는다(선 채로는 발밑).
            float3 velocity     = pController->getVelocity();
            velocity._y         = 0.0f;
            const float32 speed = velocity.getLength();
            float3        probe = foot;
            if ( speed > MathUtil::kCoarseEpsilon )
                probe = foot + velocity * ( ( _bodyRadius + grid._cellSize ) / speed );
            const float3  localProbe = float3::transform( probe, worldToLocal );
            const uint32  cell       = grid.findCell( localProbe._x, localProbe._z );
            const float32 carved     = cell < grid.getCellCount() ? static_cast<float32>( _listCellDepth[cell] ) / DeepGroundGrid::kStepsPerMeter : 0.0f;
            const float32 remaining  = cell < grid.getCellCount() ? MathUtil::max( _depth - carved, 0.0f ) : 0.0f;
            pController->applyMoveScale( DeepGroundGrid::computeMoveScale( remaining, _fullSlowDepth, _minMoveScale ) );
            grid.carve( _listCellDepth, local._x, local._z, _bodyRadius, carveDepth );
            if ( _footprint.isSet() )
                manager.getSubsystem<SurfaceDeformSubsystem>().stamp( _footprint, foot, 0.0f );
        }
    }
} // namespace sw
