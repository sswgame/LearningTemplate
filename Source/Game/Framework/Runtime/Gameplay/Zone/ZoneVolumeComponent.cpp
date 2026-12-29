#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneVolumeComponent.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Zone/IZoneBehavior.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneSystem.h"

#include "shared/effects/vfx_module_math.hlsli"

namespace sw
{
    namespace
    {
        struct ZoneVolumeComponentInternal
        {
            static constexpr float32 kMinCellHalfSize = 0.01f; ///< 셀을 정하는 반 크기 하한(m) — 속성 하한(Half Extents Min)과 같고, 코드로 0 을 넣어도 셀이 0 이 되지 않게 한다
            static constexpr float32 kRigidBodyHeight = 1.0f;  ///< 강체의 잠긴 비율 분모(m) — 상자 · 통 · 파편 크기. 부피 정밀도는 바디의 부력 계산(밀도)이 맡는다
        };

        /** @brief 모양 하나의 로컬 반 크기 · 안팎과 깊이 판정 · 힘장 모양 값입니다. 퍼짐 @p growth 는 수평으로만 — 독가스가 땅을 따라 번진다. */
        struct ZoneVolumeShapeRow
        {
            float3 ( *_pComputeHalfExtents )( const float3& halfExtents, float32 growth );
            /** @brief 로컬 위치 @p offset 이 안이면 깊이(0..1)를 냅니다. 꼭대기 높이가 반 높이가 아닌 모양만 @p outTopLocal 을 고칩니다. */
            bool ( *_pTrySample )( const float3& offset, const float3& half, float32& outDepth01, float32& outTopLocal );
            uint32 _fieldShape;
        };

        struct ZoneVolumeShapeOps
        {
            // 상자는 반 크기, 구는 반지름 x, 원기둥은 반지름 x · 반 높이 y 다.
            static float3 computeBoxHalfExtents( const float3& halfExtents, float32 growth ) { return halfExtents + float3{ growth, 0.0f, growth }; }
            static float3 computeSphereHalfExtents( const float3& halfExtents, float32 growth )
            {
                return float3{ halfExtents._x + growth, halfExtents._x, halfExtents._x + growth };
            }
            static float3 computeCylinderHalfExtents( const float3& halfExtents, float32 growth )
            {
                return float3{ halfExtents._x + growth, halfExtents._y, halfExtents._x + growth };
            }

            static bool trySampleBox( const float3& offset, const float3& half, float32& outDepth01, float32& )
            {
                const bool bInside = MathUtil::abs( offset._x ) <= half._x && MathUtil::abs( offset._y ) <= half._y && MathUtil::abs( offset._z ) <= half._z;
                if ( bInside == false )
                    return false;
                outDepth01 = MathUtil::min( 1.0f - MathUtil::abs( offset._x ) / half._x, 1.0f - MathUtil::abs( offset._z ) / half._z );
                return true;
            }
            static bool trySampleSphere( const float3& offset, const float3& half, float32& outDepth01, float32& outTopLocal )
            {
                const float32 radius = half._x;
                const float32 length = offset.getLength();
                if ( length > radius )
                    return false;
                outDepth01  = 1.0f - length / radius;
                outTopLocal = radius;
                return true;
            }
            static bool trySampleCylinder( const float3& offset, const float3& half, float32& outDepth01, float32& )
            {
                const float32 radius     = half._x;
                const float32 horizontal = offset.getHorizontal().getLength();
                if ( horizontal > radius || MathUtil::abs( offset._y ) > half._y )
                    return false;
                outDepth01 = 1.0f - horizontal / radius;
                return true;
            }
        };

        constexpr EnumArray<ZoneVolumeShape, ZoneVolumeShapeRow> kArrZoneVolumeShapeRow = EnumArray<ZoneVolumeShape, ZoneVolumeShapeRow>::makeKeyed( {
            {     ZoneVolumeShape::Box,                { &ZoneVolumeShapeOps::computeBoxHalfExtents, &ZoneVolumeShapeOps::trySampleBox, SW_VFX_FIELD_SHAPE_BOX }},
            {  ZoneVolumeShape::Sphere,       { &ZoneVolumeShapeOps::computeSphereHalfExtents, &ZoneVolumeShapeOps::trySampleSphere, SW_VFX_FIELD_SHAPE_SPHERE }},
            {ZoneVolumeShape::Cylinder, { &ZoneVolumeShapeOps::computeCylinderHalfExtents, &ZoneVolumeShapeOps::trySampleCylinder, SW_VFX_FIELD_SHAPE_CYLINDER }},
        } );
    } // namespace

    ZoneVolumeComponent::ZoneVolumeComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _compiled{}
        , _tracker{}
        , _listCandidateScratch{}
        , _listKeyScratch{}
        , _sourceName{}
        , _bReady{ SW_FALSE }
        , _bOpened{ SW_FALSE }
        , _bIgnoreSpawnInside{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ZoneVolumeComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        ZoneOccupantIndex::addLayerReader( manager );
        (void)ZoneSystem::getOrCreate<ZoneVolumeComponent>( manager );
    }

    void ZoneVolumeComponent::onUnregister( GameObjectManager& manager )
    {
        ZoneOccupantIndex::removeLayerReader( manager );
        ZoneSystem::releaseIfUnused<ZoneVolumeComponent>( manager );
        SceneComponent::onUnregister( manager );
    }

    void ZoneVolumeComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        _tracker.setIgnoreSpawnInside( _bIgnoreSpawnInside );
        if ( const GameObjectManager* pManager = findManager() )
            _tracker.markAppeared( *pManager );
        activateZone();
    }

    void ZoneVolumeComponent::onEndPlay()
    {
        // 영역이 사라지면 안의 대상은 나간 것이다 — 이탈 할 일(이펙트 지우기 · 끌려감 해제)이 돈다.
        GameObject&              owner    = getOwner();
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr && _bReady == SW_TRUE )
        {
            const ActionSource source{ getSourceName(), owner.getHandle() };
            _tracker.exitAllOccupants( *pManager, _compiled, source );
        }
        if ( pManager != nullptr )
            pManager->getSubsystem<ForceFieldSubsystem>().removeFieldList( owner.getObjectID() );
        SceneComponent::onEndPlay();
    }

    void ZoneVolumeComponent::releaseOccupants( GameObjectManager& manager )
    {
        _tracker.markAppeared( manager ); // 꺼진 동안 프레임마다 불린다 — 다시 켜지는 프레임까지 나타남 창을 열어 둔다(다시 켜짐은 나타남이다)
        GameObject& owner       = getOwner();
        const bool  bOwnerReady = _bReady != SW_FALSE;
        manager.getSubsystem<ForceFieldSubsystem>().removeFieldList( owner.getObjectID() ); // 꺼진 영역의 힘은 이펙트 · 천에도 없다
        if ( bOwnerReady == false || _tracker.getOccupants().empty() )
            return;
        const ActionSource source{ getSourceName(), owner.getHandle() };
        _tracker.exitAllOccupants( manager, _compiled, source );
    }

    float32 ZoneVolumeComponent::getHorizontalReach() const
    {
        // 월드 경계 상자의 수평 반 크기 중 큰 쪽이다 — 회전 · 배율이 든다. 오너가 없으면 로컬 반 크기다.
        const AABB worldBox = tryComputeWorldBounds( getWorldMatrix() );
        return MathUtil::max( worldBox._max._x - worldBox._min._x, worldBox._max._z - worldBox._min._z ) * 0.5f;
    }

    bool ZoneVolumeComponent::tryComputeStreamingBounds( AABB& outBox ) const
    {
        outBox = tryComputeWorldBounds( getWorldMatrix() );
        return true;
    }

    AABB ZoneVolumeComponent::tryComputeWorldBounds( const float4x4& world ) const
    {
        const float3 half = computeLocalHalfExtents();
        return AABB{ -half, half }.transformedBy( world );
    }

    float3 ZoneVolumeComponent::computeLocalHalfExtents() const
    {
        return kArrZoneVolumeShapeRow[_shape]._pComputeHalfExtents( _halfExtents, _growth );
    }

    bool ZoneVolumeComponent::composeProfile( ZoneProfile& outProfile ) const
    {
        StringBuilder<constant::buffer::kMax256> sourceNameBuilder;
        sourceNameBuilder.appendFormat( "zone volume '%#'", getOwnerName().c_str() );
        const string                        sourceName = sourceNameBuilder.toString();
        const shared_ptr<const ZoneProfile> pProfile   = _zoneProfile.load().snapshot();
        if ( pProfile == nullptr )
        {
            SW_LOG_ERROR_ID( "Zone.ProfileMissing", "%#: zone profile '%#' could not be read", sourceName, _zoneProfile.empty() ? "(none)" : _zoneProfile.path().c_str() );
            return false;
        }
        outProfile = *pProfile;
        return outProfile.applyOverrides( _listModuleOverride, sourceName );
    }

    void ZoneVolumeComponent::setIgnoreSpawnInside( bool bIgnore )
    {
        _bIgnoreSpawnInside = bIgnore;
        _tracker.setIgnoreSpawnInside( bIgnore );
    }

    void ZoneVolumeComponent::configure( string_view profilePath, ZoneVolumeShape shape, const float3& halfExtents )
    {
        _zoneProfile = profilePath;
        _shape       = shape;
        _halfExtents = halfExtents;
        _bOpened     = SW_FALSE;
        _bReady      = SW_FALSE;
    }

    void ZoneVolumeComponent::activateZone()
    {
        if ( _bOpened == SW_TRUE )
            return;
        _bOpened                = SW_TRUE;
        const GameObject& owner = getOwner();
        // 깊이는 반 크기 · 반지름으로 나눈다(`trySampleInWorld`). 칸 하한(Half Extents Min)은 데이터만 보므로 코드로 정한 크기(`configure`)도 여기서 본다.
        const float32 minHalf = ZoneVolumeComponentInternal::kMinCellHalfSize;
        // z 반 크기는 모양의 것이다(구 · 원기둥은 반지름 x)
        const float32 shapeHalfZ  = kArrZoneVolumeShapeRow[_shape]._pComputeHalfExtents( _halfExtents, 0.0f )._z;
        const bool    bShapeEmpty = _halfExtents._x < minHalf || _halfExtents._y < minHalf || shapeHalfZ < minHalf;
        if ( bShapeEmpty )
        {
            SW_LOG_ERROR_ID( "Zone.VolumeShapeEmpty", "지역 볼륨 '%#' 는 돌지 않는다: 반 크기(%#, %#, %#)가 %# m 보다 작다", owner.getName().c_str(), _halfExtents._x, _halfExtents._y,
                             _halfExtents._z, minHalf );
            return;
        }
        ZoneProfile composed;
        if ( composeProfile( composed ) == false )
            return;
        // 참조(이펙트 · 스킬)는 게임의 어빌리티 카탈로그로 본다 — 틀리면 이 영역은 돌지 않는다(반쯤 맞은 효과로 돌지 않는다).
        StringBuilder<constant::buffer::kMax256> sourceNameBuilder;
        sourceNameBuilder.appendFormat( "%# (volume '%#')", _zoneProfile.path().c_str(), owner.getName().c_str() );
        const string sourceName = sourceNameBuilder.toString();
        if ( _compiled.compile( composed, sourceName, GameInstanceSubsystem::findSubsystem<const AbilityCatalog>() ) == false )
        {
            SW_LOG_ERROR_ID( "Zone.VolumeNotReady", "Zone volume '%#' does not run: its profile did not load (see the errors above)", owner.getName().c_str() );
            return;
        }
        StringBuilder<constant::buffer::kMax256> actionSourceName;
        actionSourceName.appendFormat( "volume:%#", owner.getName().c_str() );
        _sourceName = hashed_string( actionSourceName.view() ); // 프레임마다 글을 이어 이름을 찾지 않게 한 번 짓는다(표면 지역의 `_sourceName` 과 같다)
        _bReady     = SW_TRUE;
        if ( GameObjectManager* pManager = owner.getMutableManager() )
            ZoneTracker::onZoneOpened( *pManager, _compiled );
    }

    bool ZoneVolumeComponent::trySampleAt( const float3& position, float32 bodyHeight, ZoneSample& outSample ) const
    {
        const float4x4 world = getWorldMatrix();
        return trySampleInWorld( world, world.inverse(), position, bodyHeight, outSample );
    }

    bool ZoneVolumeComponent::trySampleInWorld( const float4x4& world, const float4x4& worldInverse, const float3& position, float32 bodyHeight, ZoneSample& outSample ) const
    {
        // 모양은 오너 로컬 공간에서 잰다 — 회전 · 배율이 든다(언리얼 볼륨 브러시 · 유니티 트리거 콜라이더가 트랜스폼을 따르는 것과 같다).
        const float3 offset   = float3::transform( position, worldInverse );
        const float3 half     = _halfExtents + float3{ _growth, 0.0f, _growth }; // 퍼짐은 수평으로 — 독가스가 땅을 따라 번진다
        float32      depth01  = 0.0f;
        float32      topLocal = half._y;
        if ( kArrZoneVolumeShapeRow[_shape]._pTrySample( offset, half, depth01, topLocal ) == false )
            return false;
        const float3 pullCenter     = float3::transform( _pullCenterOffset, world );
        const float3 top            = float3::transform( float3{ 0.0f, topLocal, 0.0f }, world );
        outSample                   = ZoneSample{};
        outSample._position         = position;
        outSample._center           = pullCenter;
        outSample._flowDirection    = computeFlowDirection( world, position );
        outSample._zoneDepth01      = MathUtil::saturate( depth01 );
        outSample._distanceToCenter = float3::getHorizontalDistance( position, pullCenter );
        outSample._immersion        = bodyHeight > 0.0f ? MathUtil::saturate( ( top._y - position._y ) / bodyHeight ) : 0.0f;
        outSample._contactNormalUp  = 1.0f;
        return true;
    }

    float3 ZoneVolumeComponent::computeFlowDirection( const float4x4& world, const float3& position ) const
    {
        float3  best{};
        float32 bestDistanceSquared = 0.0f;
        for ( size_t index = 1; index < _listFlowPoint.size(); ++index )
        {
            const float3  from   = float3::transform( _listFlowPoint[index - 1], world );
            const float3  to     = float3::transform( _listFlowPoint[index], world );
            const float32 length = ( to - from ).getLength();
            if ( length <= 0.0f )
                continue;
            const float32 distanceSquared = float3::getDistanceSquaredToSegment( position, from, to );
            if ( best.getLengthSquared() == 0.0f || distanceSquared < bestDistanceSquared )
            {
                best                = ( to - from ) * ( 1.0f / length );
                bestDistanceSquared = distanceSquared;
            }
        }
        return best;
    }

    void ZoneVolumeComponent::updateZone( GameObjectManager& manager, float32 deltaTime )
    {
        GameObject& owner = getOwner();
        if ( _bReady == SW_FALSE )
            return;
        _age += deltaTime;
        if ( _growthRate > 0.0f )
            _growth = MathUtil::min( _maxGrowth, _growth + _growthRate * deltaTime );

        // 안에 든 물리 개체를 고른다 — 캐릭터는 발, 움직이는 강체는 중심. 한 오브젝트에 둘이 있으면 캐릭터 쪽 하나다(거르기는 질의가 한다).
        _tracker.beginFrame();
        // 후보는 회전 · 배율을 든 월드 경계 상자의 수평 사각형으로 받는다.
        const float4x4 world        = getWorldMatrix();
        const float4x4 worldInverse = world.inverse(); // 후보마다 풀지 않고 프레임에 한 번
        const AABB     worldBox     = tryComputeWorldBounds( world );
        const float32  halfZ        = kArrZoneVolumeShapeRow[_shape]._pComputeHalfExtents( _halfExtents, 0.0f )._z;
        // 셀은 퍼짐을 뺀 반 크기의 두 배다 — 퍼지는 볼륨이 셀을 프레임마다 키워 색인을 다시 짓지 않게(셀은 성능만 바꾼다).
        const float32 cellSize = MathUtil::max( MathUtil::max( _halfExtents._x, halfZ ), ZoneVolumeComponentInternal::kMinCellHalfSize ) * 2.0f;
        ZoneOccupantIndex::queryCandidates( manager, cellSize, worldBox._min._x, worldBox._min._z, worldBox._max._x, worldBox._max._z, _listKeyScratch, _listCandidateScratch );
        for ( const ZoneOccupantCandidate& candidate : _listCandidateScratch )
        {
            if ( candidate._pObject == &owner )
                continue;
            ZoneSample sample;
            const bool bInside = candidate._pController != nullptr
                                   ? trySampleInWorld( world, worldInverse, candidate._pController->getWorldPosition(), candidate._pController->getScaledCapsuleHeight(), sample )
                                   : trySampleInWorld( world, worldInverse, candidate._pBody->getWorldPosition(), ZoneVolumeComponentInternal::kRigidBodyHeight, sample );
            if ( bInside )
                _tracker.touch( *candidate._pObject, sample );
        }
        const ActionSource source{ getSourceName(), owner.getHandle() };
        _tracker.dispatchOverlapEvents( manager, _compiled, source, deltaTime );
        publishForceFieldList( manager, world );

        // 수명이 끝난 런타임 영역은 오브젝트째 지운다 — 끝(onEndPlay)이 안의 대상을 내보낸다.
        const bool bLifetimeOver = _lifetime > Duration::zero() && _age >= _lifetime.toSecondsFloat32();
        if ( bLifetimeOver && owner.isPendingDestroy() == false )
            manager.destroyGameObject( &owner );
    }

    void ZoneVolumeComponent::publishForceFieldList( GameObjectManager& manager, const float4x4& world ) const
    {
        // shortcut: 힘장은 월드 축 정렬이다 — 돌린 상자는 감싸는 상자가 되고 당김 중심 오프셋은 빠진다, 돌린 상자 · 비낀 중심의 영역을 이펙트가 타면 힘장에 축을 싣는다
        shadermath::VFXForceField volume{};
        const AABB                worldBox = tryComputeWorldBounds( world );
        volume._center                     = ( worldBox._min + worldBox._max ) * 0.5f;
        volume._halfExtents                = ( worldBox._max - worldBox._min ) * 0.5f;
        volume._shape                      = kArrZoneVolumeShapeRow[_shape]._fieldShape;

        vector<shadermath::VFXForceField> listForce;
        for ( const ZoneCompiledBehavior& module : _compiled.getModules() )
        {
            module._pProcessor->appendForceField( module, volume, listForce );
        }
        manager.getSubsystem<ForceFieldSubsystem>().publishFieldList( getOwner().getObjectID(), std::move( listForce ) );
    }
} // namespace sw
