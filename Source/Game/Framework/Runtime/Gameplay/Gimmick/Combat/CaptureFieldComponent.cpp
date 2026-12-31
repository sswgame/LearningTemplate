#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/CaptureFieldComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"

#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    /** @brief 붙잡는 힘장의 걸음을 틱 뒤에 등록 순서로 돌립니다(남의 탄 · 강체를 쓴다). */
    class CaptureFieldSystem final : public ComponentFrameSystem<CaptureFieldSystem, CaptureFieldComponent, &CaptureFieldComponent::runPendingSteps>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "CaptureFieldSystem";
    };

    namespace
    {
        struct CaptureFieldComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "CPTF" };
            /** @brief 지역 볼륨이 같은 오브젝트 id 로 게시하므로 게시자 번호를 갈라 둔다(서로의 필드를 덮지 않는다). */
            static constexpr uint64  kFieldOwnerBit = 1ull << 63;
            static constexpr float32 kFieldDrag     = 4.0f; ///< 궤도 속도를 따라잡는 비율(1/s)

            static const hashed_string& getDamageType()
            {
                static const hashed_string s_type( "CaptureField" );
                return s_type;
            }

            static void serializeSeat( StateIO& io, CaptureSeat& seat )
            {
                io.value( seat._position );
                io.value( seat._velocity );
                io.value( seat._incomingVelocity );
                io.value( seat._entryOffset );
                io.value( seat._key );
                io.value( seat._pathCursor );
                io.value( seat._age );
                io.value( seat._sourceIndex );
            }

            static void serializeRecord( StateIO& io, BodyCaptureSource::Record& record )
            {
                io.objectID( record._objectID );
                io.enumValue( record._bodyType );
            }

            static float3 getAimDirection( const CaptureSeat& /*seat*/, const float3& /*center*/, const float3& aim ) { return aim; }
            static float3 getReturnDirection( const CaptureSeat& seat, const float3& /*center*/, const float3& /*aim*/ ) { return seat._incomingVelocity * -1.0f; }
            static float3 getBurstDirection( const CaptureSeat& seat, const float3& center, const float3& /*aim*/ ) { return seat._position - center; }
        };

        SW_COMPONENT_STATE_CODEC( CaptureFieldComponent )
    } // namespace

    CaptureFieldComponent::CaptureFieldComponent( GameObject& owner )
        : Component{ owner }
        , _bBurstOnOverflow{ SW_FALSE }
    {
    }

    void CaptureFieldComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _surfaceTableRef = SurfaceTypeCatalog::findDefault(); // 못 읽으면 `findDefault` 가 오류를 남긴다
        if ( _listPathPoint.empty() )
            SW_LOG_ERROR_ID( "CaptureField.NoPathPoints", "CaptureField '%#' has no _listPathPoint - it grabs nothing", getOwner().getName().c_str() );

        // 왜곡 구는 시작할 때 꺼 둔 채 만든다 — 걸음 안에서 오브젝트를 만들지 않는다(`AreaIndicatorComponent` 와 같은 방식).
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr || _distortionMaterialPath.empty() )
            return;
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "%#_Distortion", getOwner().getName().c_str() );
        GameObject* const pDistortion = pManager->createGameObject( hashed_string( name.view() ) );
        if ( pDistortion == nullptr )
            return;
        pDistortion->setTransient( true );
        MeshComponent* const pMesh = pDistortion->addComponent<MeshComponent>();
        if ( pMesh != nullptr )
        {
            pMesh->setMeshID( MeshAssetFormat::kBuiltinSphere );
            pMesh->setMaterialPath( _distortionMaterialPath );
            PrimitiveRenderFlags flags = pMesh->getRenderFlags();
            flags._bCastShadow         = false;
            pMesh->setRenderFlags( flags );
        }
        pDistortion->setActive( false );
        _distortionObject = pDistortion->getHandle();
    }

    void CaptureFieldComponent::onEndPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            releaseAll( *pManager, _releaseMode );
            pManager->destroyGameObject( _distortionObject );
        }
        Component::onEndPlay();
    }

    void CaptureFieldComponent::onOwnerActiveInHierarchyChanged()
    {
        const GameObjectManager* const pManager     = findManager();
        const bool                     bNothingToDo = getOwner().isActiveInHierarchy() || _listSeat.empty();
        if ( bNothingToDo || pManager == nullptr )
            return;
        const ComponentHandle self = getHandle();
        pManager->executeOrDeferPostTickOnScene( [self]( GameObjectManager& sceneManager )
        {
            CaptureFieldComponent* const pField = static_cast<CaptureFieldComponent*>( sceneManager.resolveComponent( self ) );
            if ( pField != nullptr )
                pField->releaseAll( sceneManager, pField->_releaseMode );
        } );
    }

    void CaptureFieldComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &CaptureFieldComponent::stepOnce );
    }

    void CaptureFieldComponent::stepOnce()
    {
        ++_pendingStepCount; // 남의 것(탄 · 강체)을 쓰는 일은 `CaptureFieldSystem` 이 틱 뒤에 한다
    }

    void CaptureFieldComponent::runPendingSteps( GameObjectManager& manager )
    {
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            step( manager );
        }
    }

    void CaptureFieldComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        manager.acquireFrameSystem<CaptureFieldSystem>();
    }

    void CaptureFieldComponent::onUnregister( GameObjectManager& manager )
    {
        manager.releaseFrameSystem<CaptureFieldSystem>();
        Component::onUnregister( manager );
    }

    void CaptureFieldComponent::onWorldOriginShifted( const float3& delta )
    {
        for ( CaptureSeat& seat : _listSeat )
        {
            seat._position += delta;
        }
        _projectileSource.getMutableHeld().applyWorldOffset( delta );
        _projectileSource.getMutableReleased().applyWorldOffset( delta );
    }

    void CaptureFieldComponent::serializeState( StateIO& io )
    {
        const GameObjectManager* const pManager        = findManager();
        const bool                     bNothingHeld    = _listSeat.empty() && _projectileSource.getMutableReleased().getProjectiles().empty();
        const bool                     bNothingToCarry = io.isWriting() && bNothingHeld;
        if ( bNothingToCarry || pManager == nullptr )
            return;
        // 뜬 때와 되돌릴 때의 월드 원점이 다를 수 있다 — 자리는 절대로 싣는다.
        const WorldOrigin&                origin   = pManager->getWorldOrigin();
        vector<CaptureSeat>               listSeat = _listSeat;
        vector<BodyCaptureSource::Record> listRecord{ _bodySource.getMutableRecords() };
        ProjectileSimulation              held     = _projectileSource.getMutableHeld();
        ProjectileSimulation              released = _projectileSource.getMutableReleased();
        for ( CaptureSeat& seat : listSeat )
        {
            seat._position = origin.toAbsolute( seat._position );
        }
        held.applyWorldOffset( origin.toAbsolute( float3{} ) );
        released.applyWorldOffset( origin.toAbsolute( float3{} ) );
        io.header( CaptureFieldComponentInternal::kStateFormat );
        io.list( listSeat, []( StateIO& entryIO, CaptureSeat& seat )
        { CaptureFieldComponentInternal::serializeSeat( entryIO, seat ); } );
        io.list( listRecord, []( StateIO& entryIO, BodyCaptureSource::Record& record )
        { CaptureFieldComponentInternal::serializeRecord( entryIO, record ); } );
        io.value( held );
        io.value( released );
        if ( io.isWriting() )
        {
            for ( CaptureSeat& seat : listSeat )
            {
                if ( seat._sourceIndex != kProjectileSource )
                    io.remapObjectID( seat._key ); // 쓰기에서는 기록만 한다
            }
            return;
        }
        io.end();
        if ( io.isOk() == false )
            return;
        for ( CaptureSeat& seat : listSeat )
        {
            if ( io.validate( seat._sourceIndex < kSourceCount ) == false )
                return;
            if ( seat._sourceIndex != kProjectileSource )
                io.remapObjectID( seat._key ); // 탄의 열쇠는 탄 번호고 그 밖은 오브젝트 id 다
            seat._position = origin.toLocal( seat._position );
        }
        held.applyWorldOffset( origin.toLocal( float3{} ) );
        released.applyWorldOffset( origin.toLocal( float3{} ) );
        _listSeat                              = std::move( listSeat );
        _bodySource.getMutableRecords()        = std::move( listRecord );
        _projectileSource.getMutableHeld()     = std::move( held );
        _projectileSource.getMutableReleased() = std::move( released );
    }

    bool CaptureFieldComponent::tryComputeFrame( float3& outCenter, float3& outAim ) const
    {
        const SceneComponent* const pScene = findOwnerScene();
        if ( pScene == nullptr )
            return false;
        outCenter = float3::transform( _anchorOffset, pScene->getWorldMatrix() );
        outAim    = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() ).normalized();
        return true;
    }

    ICaptureSource& CaptureFieldComponent::getSource( uint32 sourceIndex )
    {
        if ( sourceIndex == kProjectileSource )
            return _projectileSource;
        return _bodySource;
    }

    void CaptureFieldComponent::releaseSeat( GameObjectManager& manager, const CaptureSeat& seat, CaptureReleaseMode mode )
    {
        float3 center{};
        float3 aim{ 0.0f, 0.0f, 1.0f };
        (void)tryComputeFrame( center, aim ); // 씬 자리가 없으면 원점 · 앞 방향으로 놓는다(놓지 않으면 얼어붙는다)
        const float3 velocity = seat.computeReleaseVelocity( mode, center, aim, _releaseSpeed );
        const bool   bHoming  = CaptureReleaseModeInfo::get( mode )._bHoming;
        _projectileSource.setTurnRate( bHoming ? MathUtil::toRadian( _releaseHomingRate ) : 0.0f );
        getSource( seat._sourceIndex ).release( manager, seat._key, seat._position, velocity );
        ++_releaseCount;
    }

    void CaptureFieldComponent::releaseAll( GameObjectManager& manager, CaptureReleaseMode mode )
    {
        _projectileSource.setOwner( _team, ProjectileTargetID{} );
        for ( const CaptureSeat& seat : _listSeat )
        {
            releaseSeat( manager, seat, mode );
        }
        _listSeat.clear();
        _heldCount = 0;
        // 발산의 그림: 먼지 · 천이 함께 터진다. 놓은 강체는 속도를 직접 받았으므로 바디는 밀지 않는다.
        float3 center{};
        float3 aim{};
        if ( CaptureReleaseModeInfo::get( mode )._bRadialImpulse && tryComputeFrame( center, aim ) )
            manager.getSubsystem<ForceFieldSubsystem>().addRadialImpulse( center, _radius, _releaseSpeed, false );
        publishForceField( manager );
    }

    void CaptureFieldComponent::publishForceField( GameObjectManager& manager )
    {
        using Internal = CaptureFieldComponentInternal;
        vector<shadermath::VFXForceField> listForce;
        float3                            center{};
        float3                            aim{};
        const bool                        bHasField = _listSeat.empty() == false && _radius > 0.0f;
        if ( bHasField && tryComputeFrame( center, aim ) )
        {
            shadermath::VFXForceField field{};
            field._center       = center;
            field._halfExtents  = float3{ _radius, _radius, _radius };
            field._shape        = SW_VFX_FIELD_SHAPE_SPHERE;
            field._gravityScale = 0.0f;
            field._direction    = SW_VFX_FIELD_DIRECTION_SWIRL;
            field._drag         = Internal::kFieldDrag;
            field._flow         = float3{ _orbitSpeed, _orbitSpeed, _orbitSpeed };
            listForce.push_back( field );
            // 도는 원을 유지하는 구심 가속(v² / r)
            const float32 pull  = _orbitSpeed * _orbitSpeed / _radius;
            field._direction    = SW_VFX_FIELD_DIRECTION_TO_CENTER;
            field._drag         = 0.0f;
            field._flow         = float3{};
            field._gravityScale = 1.0f;
            field._strength     = float3{ pull, pull, pull };
            listForce.push_back( field );
        }
        _publishedFieldCount = static_cast<int32>( listForce.size() );
        manager.getSubsystem<ForceFieldSubsystem>().publishFieldList( getOwner().getObjectID() | Internal::kFieldOwnerBit, std::move( listForce ) );
        updateDistortion( manager, center, _publishedFieldCount > 0 );
    }

    void CaptureFieldComponent::updateDistortion( GameObjectManager& manager, const float3& center, bool bHasField )
    {
        const float32 held   = static_cast<float32>( _listSeat.size() ) / static_cast<float32>( MathUtil::max( _capacity, 1 ) );
        _distortionIntensity = bHasField ? _distortionStrength * MathUtil::saturate( held ) : 0.0f;

        GameObject* const    pDistortion = manager.resolveGameObject( _distortionObject );
        MeshComponent* const pMesh       = pDistortion != nullptr ? pDistortion->getComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return;
        if ( bHasField == false )
        {
            pDistortion->setActive( false );
            return;
        }
        pMesh->setWorldPosition( center );
        // 내장 "Sphere" 의 반지름은 0.5 다
        const float32 diameter = _radius * 2.0f;
        pMesh->setLocalScale( float3{ diameter, diameter, diameter } );
        MaterialInstance* const pInstance = pMesh->getOrCreateMaterialInstance();
        if ( pInstance != nullptr )
        {
            static const hashed_string s_strength( "_strength" );
            pInstance->setScalarParameter( s_strength, _distortionIntensity );
        }
        pDistortion->setActive( true );
    }

    void CaptureFieldComponent::releaseHeld()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
            releaseAll( *pManager, _releaseMode );
    }

    void CaptureFieldComponent::captureNew( GameObjectManager& manager, const vector<float3>& listOrbit )
    {
        float3 center{};
        float3 aim{};
        if ( tryComputeFrame( center, aim ) == false || listOrbit.empty() )
            return;
        const int32 freeCount = MathUtil::max( 0, _capacity - static_cast<int32>( _listSeat.size() ) );
        // 넘치면 터지는 힘장은 하나를 더 받아 본다.
        uint32 wanted = static_cast<uint32>( freeCount ) + ( _bBurstOnOverflow == SW_TRUE ? 1u : 0u );
        _projectileSource.setExcludedTags( _excludedShotTags );
        _bodySource.setBodyTags( _bodyTags );
        for ( uint32 sourceIndex = 0; sourceIndex < kSourceCount && wanted > 0; ++sourceIndex )
        {
            _listTakenScratch.clear();
            getSource( sourceIndex ).capture( manager, center, _radius, wanted, _listTakenScratch );
            for ( const CapturedObject& taken : _listTakenScratch )
            {
                CaptureSeat seat;
                seat._key              = taken._key;
                seat._sourceIndex      = sourceIndex;
                seat._incomingVelocity = taken._velocity;
                seat.seatAt( listOrbit, center, taken._position );
                _listSeat.push_back( seat );
                ++_captureCount;
            }
            wanted -= MathUtil::min( wanted, static_cast<uint32>( _listTakenScratch.size() ) );
        }
    }

    void CaptureFieldComponent::step( GameObjectManager& manager )
    {
        float3 center{};
        float3 aim{};
        if ( tryComputeFrame( center, aim ) == false )
            return;
        const float4x4& world = findOwnerScene()->getWorldMatrix();
        _listOrbitScratch.clear();
        for ( const float3& point : _listPathPoint )
        {
            _listOrbitScratch.push_back( float3::transformVector( point, world ) );
        }
        _projectileSource.setOwner( _team, ProjectileTargetID{} );
        captureNew( manager, _listOrbitScratch );
        if ( _bBurstOnOverflow == SW_TRUE && static_cast<int32>( _listSeat.size() ) > _capacity )
        {
            releaseAll( manager, CaptureReleaseMode::Burst );
            ++_overflowCount;
        }
        const float32 holdTime = _holdDuration.toSecondsFloat32();
        (void)VectorUtil::removeIf( _listSeat, [this, &manager, &center, holdTime]( CaptureSeat& seat )
        {
            seat.advance( _listOrbitScratch, center, _orbitSpeed, constant::time::kDefaultFixedStepSeconds );
            ICaptureSource& source = getSource( seat._sourceIndex );
            if ( source.drive( manager, seat._key, seat._position ) == false )
            {
                source.release( manager, seat._key, seat._position, float3{} ); // 없어진 것의 기록을 지운다
                return true;
            }
            const bool bExpired = holdTime > 0.0f && seat._age >= holdTime;
            if ( bExpired )
                releaseSeat( manager, seat, _releaseMode );
            return bExpired;
        } );
        _heldCount = static_cast<int32>( _listSeat.size() );
        publishForceField( manager );
        stepReleased( manager );
    }

    void CaptureFieldComponent::stepReleased( GameObjectManager& manager )
    {
        ProjectileSimulation& released = _projectileSource.getMutableReleased();
        if ( released.getProjectiles().empty() )
            return;
        manager.getTagIndex().findObjectsWithTags( _targetTags, _listTagged );
        _listShotTarget.clear();
        for ( const GameObject* pObject : _listTagged )
        {
            const SceneComponent* const pScene = pObject->getPrimarySceneComponent();
            if ( pScene != nullptr )
                _listShotTarget.push_back( TurretShotTarget{ pScene->getWorldPosition(), pObject->getObjectID() } );
        }
        const ScenePhysicsRaycastQuery sceneQuery{ manager };
        TurretShotWorld                world{ _listShotTarget, _hitRadius, sceneQuery, getOwner().getObjectID() };
        if ( _surfaceTableRef != nullptr )
            world.setSurfaceContext( manager, *_surfaceTableRef, _releasedShotTags );
        // shortcut: 놓아 보낸 탄의 폭발은 바람이 없다(속도는 쏜 포탑의 것이고 탄 상태에 실리지 않는다). 필요하면 `ProjectileState` 에 싣는다.
        const vector<ProjectileEvent>& listEvent = released.step( constant::time::kDefaultFixedStepSeconds, world );
        TurretShotWorld::publishSmokeHoles( manager, released, listEvent );
        for ( const ProjectileEvent& event : listEvent )
        {
            _hitCount += static_cast<int32>( world.applyEvent( manager, getOwner(), event, CaptureFieldComponentInternal::getDamageType() ) );
        }
    }

    const CaptureReleaseModeInfo& CaptureReleaseModeInfo::get( CaptureReleaseMode mode )
    {
        using Internal = CaptureFieldComponentInternal;
        // 접선은 곡선의 속도를 그대로 넘기고, 아직 돌지 않았으면 조준 방향이다.
        static constexpr auto kArrInfo = EnumArray<CaptureReleaseMode, CaptureReleaseModeInfo>::makeKeyed( {
            {CaptureReleaseMode::Tangent,    { &Internal::getAimDirection, true, false, false }},
            {    CaptureReleaseMode::Aim,    { &Internal::getAimDirection, false, true, false }},
            { CaptureReleaseMode::Return, { &Internal::getReturnDirection, false, true, false }},
            {  CaptureReleaseMode::Burst,  { &Internal::getBurstDirection, false, false, true }},
        } );
        return kArrInfo[mode];
    }

    float3 CaptureSeat::samplePath( const vector<float3>& listPoint, float32 cursor )
    {
        const size_t count = listPoint.size();
        if ( count == 0 )
            return float3{};
        const float32 bounded = MathUtil::max( 0.0f, cursor );
        const size_t  segment = static_cast<size_t>( bounded );
        const float32 ratio   = bounded - static_cast<float32>( segment );
        const float3& before  = listPoint[( segment + count - 1 ) % count];
        const float3& from    = listPoint[segment % count];
        const float3& to      = listPoint[( segment + 1 ) % count];
        const float3& after   = listPoint[( segment + 2 ) % count];
        return float3::catmullRom( before, from, to, after, ratio );
    }

    void CaptureSeat::seatAt( const vector<float3>& listPoint, const float3& center, const float3& position )
    {
        float32 bestDistance = MathUtil::kMaxFloat;
        for ( size_t index = 0; index < listPoint.size(); ++index )
        {
            const float32 distance = float3::getDistanceSquared( center + listPoint[index], position );
            if ( distance < bestDistance )
            {
                bestDistance = distance;
                _pathCursor  = static_cast<float32>( index );
            }
        }
        _position    = position;
        _entryOffset = listPoint.empty() ? float3{} : position - ( center + samplePath( listPoint, _pathCursor ) );
    }

    void CaptureSeat::advance( const vector<float3>& listPoint, const float3& center, float32 speed, float32 deltaTime )
    {
        const size_t count = listPoint.size();
        _age += deltaTime;
        if ( count == 0 || deltaTime <= 0.0f )
            return;
        const size_t  from   = static_cast<size_t>( _pathCursor ) % count;
        const float32 length = float3::getDistance( listPoint[from], listPoint[( from + 1 ) % count] );
        _pathCursor += length > MathUtil::kEpsilon ? speed * deltaTime / length : 1.0f;
        while ( _pathCursor >= static_cast<float32>( count ) )
        {
            _pathCursor -= static_cast<float32>( count );
        }
        const float32 entryLeft = MathUtil::max( 0.0f, 1.0f - _age / kEntryTime );
        const float3  next      = center + samplePath( listPoint, _pathCursor ) + _entryOffset * entryLeft;
        _velocity               = ( next - _position ) * ( 1.0f / deltaTime );
        _position               = next;
    }

    float3 CaptureSeat::computeReleaseVelocity( CaptureReleaseMode mode, const float3& center, const float3& aim, float32 speed ) const
    {
        const CaptureReleaseModeInfo& info = CaptureReleaseModeInfo::get( mode );
        if ( info._bKeepsOrbitVelocity && _velocity.getLengthSquared() > MathUtil::kEpsilon )
            return _velocity;
        return info._pComputeDirection( *this, center, aim ).normalizedOr( aim, MathUtil::kEpsilon ) * speed;
    }
} // namespace sw
