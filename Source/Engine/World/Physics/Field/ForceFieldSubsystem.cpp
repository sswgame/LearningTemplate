#include "pch.h"

#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"

namespace sw
{
    // 단계는 병렬 틱 · 물리 앞이다 — 틱과 다음 물리 프레임이 이번 바람을 읽는다.
    SW_SCENE_SUBSYSTEM( ForceFieldSubsystem, FrameSystems, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform }, SceneDataKindSet{} ) )

    namespace
    {
        struct ForceFieldSubsystemInternal
        {
            /** @brief @p position 에서 힘장을 감싸는 상자까지의 거리(안이면 0)입니다 — 가까운 원천을 고른다. 높이도 재야 키 큰 기둥이 밀려나지 않는다. */
            static float32 computeBoxDistance( const shadermath::VFXForceField& field, const float3& position )
            {
                const float3  offset   = position - field._center;
                const float32 outsideX = MathUtil::max( MathUtil::abs( offset._x ) - field._halfExtents._x, 0.0f );
                const float32 outsideY = MathUtil::max( MathUtil::abs( offset._y ) - field._halfExtents._y, 0.0f );
                const float32 outsideZ = MathUtil::max( MathUtil::abs( offset._z ) - field._halfExtents._z, 0.0f );
                return float3{ outsideX, outsideY, outsideZ }.getLength();
            }
        };
    } // namespace

    ForceFieldSubsystem::ForceFieldSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _listField{}
        , _listImpulse{}
        , _wind{}
        , _windTime{ 0.0f }
        , _bHasWind{ SW_FALSE }
        , _lock{}
        , _mapPublished{}
        , _listPendingImpulse{}
        , _bPublishedDirty{ false }
    {
    }

    void ForceFieldSubsystem::update( GameSeconds deltaTime )
    {
        // 바람은 프레임에 한 번만 찾는다 — 바디마다 찾으면 바디 수만큼 등록 목록을 본다.
        WindSettings wind;
        const bool   bHasWind = WindComponent::findWind( *_pManager, wind );
        _wind                 = wind;
        _bHasWind             = bHasWind ? SW_TRUE : SW_FALSE;
        _windTime += deltaTime.count();
        // 남은 시간이 있는 충격은 이번 프레임까지 읽힌다 — 프레임이 `kImpulseDuration` 보다 길어도 한 번은 읽힌다.
        VectorUtil::removeIf( _listImpulse, []( const Impulse& impulse )
        { return impulse._remaining <= 0.0f; } );
        {
            ScopedLock<SpinLock> lock{ _lock };
            _listImpulse.insert( _listImpulse.end(), _listPendingImpulse.begin(), _listPendingImpulse.end() );
            _listPendingImpulse.clear();
            if ( _bPublishedDirty )
            {
                _listField.clear();
                for ( const auto& [ownerID, listOwnerField] : _mapPublished )
                {
                    _listField.insert( _listField.end(), listOwnerField.begin(), listOwnerField.end() );
                }
                _bPublishedDirty = false;
            }
        }
        const float32 frameSeconds = deltaTime.count();
        for ( Impulse& impulse : _listImpulse )
        {
            // 마지막 프레임(과 긴 프레임)은 남은 시간만큼만 준다.
            impulse._share = frameSeconds > 0.0f ? MathUtil::min( frameSeconds, impulse._remaining ) / frameSeconds : 0.0f;
            impulse._remaining -= frameSeconds;
        }
    }

    void ForceFieldSubsystem::onSceneCleared()
    {
        _listField.clear();
        _listImpulse.clear();
        _bHasWind = SW_FALSE;
        _windTime = 0.0f;
        ScopedLock<SpinLock> lock{ _lock };
        _mapPublished.clear();
        _listPendingImpulse.clear();
        _bPublishedDirty = false;
    }

    void ForceFieldSubsystem::onWorldOriginShifted( const float3& delta )
    {
        for ( shadermath::VFXForceField& field : _listField )
        {
            field._center = field._center + delta;
        }
        for ( Impulse& impulse : _listImpulse )
        {
            impulse._field._center = impulse._field._center + delta;
        }
        ScopedLock<SpinLock> lock{ _lock };
        for ( auto& [ownerID, listOwnerField] : _mapPublished )
        {
            for ( shadermath::VFXForceField& field : listOwnerField )
            {
                field._center = field._center + delta;
            }
        }
        for ( Impulse& impulse : _listPendingImpulse )
        {
            impulse._field._center = impulse._field._center + delta;
        }
    }

    void ForceFieldSubsystem::publishFieldList( uint64 ownerID, vector<shadermath::VFXForceField> listField )
    {
        ScopedLock<SpinLock> lock{ _lock };
        if ( listField.empty() )
        {
            _bPublishedDirty = _mapPublished.erase( ownerID ) > 0 || _bPublishedDirty;
            return;
        }
        _mapPublished[ownerID].swap( listField ); // 옛 목록은 인자가 받아 잠금을 놓은 뒤 부른 쪽에서 내려간다
        _bPublishedDirty = true;
    }

    void ForceFieldSubsystem::addRadialImpulse( const float3& center, float32 radius, float32 speed, bool bPushBodies )
    {
        if ( radius <= 0.0f || speed == 0.0f )
            return;
        Impulse impulse{};
        impulse._field._center       = center;
        impulse._field._direction    = SW_VFX_FIELD_DIRECTION_RADIAL;
        impulse._field._halfExtents  = float3{ radius, radius, radius };
        impulse._field._shape        = SW_VFX_FIELD_SHAPE_SPHERE;
        impulse._field._gravityScale = 1.0f;
        // 깊이 0(가장자리) 0 에서 중심의 속도 변화까지 직선이다. 시간에 나눠 가속으로 준다.
        const float32 acceleration = speed / kImpulseDuration.toSecondsFloat32();
        impulse._field._strength   = float3{ 0.0f, acceleration * 0.5f, acceleration };
        impulse._remaining         = kImpulseDuration.toSecondsFloat32();
        impulse._share             = 0.0f; // 몫은 다음 `update` 가 준다
        impulse._bPushBodies       = bPushBodies;
        ScopedLock<SpinLock> lock{ _lock };
        _listPendingImpulse.push_back( impulse );
    }

    void ForceFieldSubsystem::NearestSourceList::insert( const Source& source )
    {
        const bool bFull = _count == SW_VFX_MAX_FORCE_FIELD;
        if ( bFull && source._distance >= _arrSource[_count - 1u]._distance )
            return; // 거리가 같으면 앞선 것(충격 먼저)이 남는다
        uint32 slot = bFull ? _count - 1u : _count;
        for ( ; slot > 0u && source._distance < _arrSource[slot - 1u]._distance; --slot )
        {
            _arrSource[slot] = _arrSource[slot - 1u];
        }
        _arrSource[slot] = source;
        if ( bFull == false )
            ++_count;
    }

    ForceFieldSubsystem::NearestSourceList ForceFieldSubsystem::findNearest( const float3& position ) const
    {
        // 모두 담기면 거리를 재지 않는다(거리 0 으로 넣어 게시한 순서 그대로 둔다).
        const bool        bMeasure = _listImpulse.size() + _listField.size() > SW_VFX_MAX_FORCE_FIELD;
        NearestSourceList nearest;
        for ( const Impulse& impulse : _listImpulse )
        {
            nearest.insert( Source{ &impulse._field, impulse._share, bMeasure ? ForceFieldSubsystemInternal::computeBoxDistance( impulse._field, position ) : 0.0f } );
        }
        for ( const shadermath::VFXForceField& field : _listField )
        {
            nearest.insert( Source{ &field, 1.0f, bMeasure ? ForceFieldSubsystemInternal::computeBoxDistance( field, position ) : 0.0f } );
        }
        return nearest;
    }

    void ForceFieldSubsystem::collectFieldList( const float3& position, vector<shadermath::VFXForceField>& outListField ) const
    {
        outListField.clear();
        const NearestSourceList nearest = findNearest( position );
        for ( uint32 index = 0; index < nearest._count; ++index )
        {
            const Source& source = nearest._arrSource[index];
            outListField.push_back( *source._pField );
            outListField.back()._strength = outListField.back()._strength * source._share;
        }
    }

    float3 ForceFieldSubsystem::computeAirVelocity( const float3& position, const float3& airVelocity ) const
    {
        const NearestSourceList nearest = findNearest( position );
        float3                  result  = airVelocity;
        for ( uint32 index = 0; index < nearest._count; ++index )
        {
            // 바깥 방향(`RADIAL`)은 충격만 쓴다 — 세기가 속도 ÷ 충격 시간인 가속이라 그 시간만큼 적분해야 게시한 속도가 된다. 속도를 그대로 더하는 읽기라 프레임의 몫을 곱하지 않는다.
            const shadermath::VFXForceField& field   = *nearest._arrSource[index]._pField;
            const float32                    seconds = field._direction == SW_VFX_FIELD_DIRECTION_RADIAL ? kImpulseDuration.toSecondsFloat32() : 1.0f;
            result                                   = shadermath::VFXModuleMath::applyField( field, position, result, float3{}, 1.0f, seconds );
        }
        return result;
    }

    float32 ForceFieldSubsystem::computeGravityScale( const float3& position ) const
    {
        PhysicsFieldSample sample{};
        for ( const shadermath::VFXForceField& field : _listField )
        {
            if ( shadermath::VFXModuleMath::computeFieldDepth( field, position ) < 0.0f )
                continue;
            PhysicsFieldSample inside{};
            inside._gravityScale = field._gravityScale;
            sample.combine( inside );
        }
        return sample._gravityScale;
    }

    float3 ForceFieldSubsystem::computeWindVelocity( const float3& position ) const
    {
        return _bHasWind == SW_TRUE ? _wind.computeVelocity( position, _windTime ) : float3{};
    }

    PhysicsFieldSample ForceFieldSubsystem::computeBodySample( const float3& position ) const
    {
        PhysicsFieldSample sample{};
        // 바람은 수평 가속(속도 × 바디를 미는 비율)이다. 흐름 · 저항으로 주면 낙하까지 저항이 붙고 물의 저항이 바람 쪽으로 끈다.
        if ( _bHasWind == SW_TRUE && _wind._bodyPush > 0.0f )
            sample._acceleration = computeWindVelocity( position ) * _wind._bodyPush;
        for ( const Impulse& impulse : _listImpulse )
        {
            if ( impulse._bPushBodies == false )
                continue;
            const float3 change  = shadermath::VFXModuleMath::applyField( impulse._field, position, float3{}, float3{}, 1.0f, 1.0f );
            sample._acceleration = sample._acceleration + change * impulse._share;
        }
        return sample;
    }

    uint32 ForceFieldSubsystem::getFieldCount() const
    {
        ScopedLock<SpinLock> lock{ _lock };
        size_t               count = 0;
        for ( const auto& [ownerID, listOwnerField] : _mapPublished )
        {
            count += listOwnerField.size();
        }
        return static_cast<uint32>( count );
    }

    uint32 ForceFieldSubsystem::getImpulseCount() const
    {
        ScopedLock<SpinLock> lock{ _lock };
        return static_cast<uint32>( _listImpulse.size() + _listPendingImpulse.size() );
    }
} // namespace sw
