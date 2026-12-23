#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/CaptureFieldComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Logging/Log.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Environment/Surface/SurfaceKindTable.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    namespace
    {
        struct CaptureFieldComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "CPTF", 0 };

            static const hashed_string& getDamageKind()
            {
                static const hashed_string s_kind( "CaptureField" );
                return s_kind;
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

            static void serializeRecord( StateIO& io, CaptureBodyRecord& record )
            {
                io.value( record._objectID );
                io.enumValue( record._bodyType, PhysicsBodyType::Dynamic );
            }
        };

        const StatefulComponentRegistrar<CaptureFieldComponent> s_captureFieldStateRegistration{ "CaptureFieldComponent" };
    } // namespace

    CaptureFieldComponent::CaptureFieldComponent( GameObject& owner )
        : Component{ owner }
        , _bBurstOnOverflow{ SW_FALSE }
    {
    }

    void CaptureFieldComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _surfaceTableRef = SurfaceKindTable::findDefault(); // 못 읽으면 `findDefault` 가 오류를 남긴다
        if ( _listPathPoint.empty() )
            SW_LOG_ERROR_ID( "CaptureField.NoPathPoints", "CaptureField '%#' has no _listPathPoint - it grabs nothing", getOwner().getName().c_str() );
    }

    void CaptureFieldComponent::onEndPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
            releaseAll( *pManager, _releaseMode );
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
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        // 남의 것(탄 · 강체)을 쓰므로 틱 뒤에 돈다.
        const ComponentHandle self = getHandle();
        pManager->executeOrDeferPostTickOnScene( [self]( GameObjectManager& sceneManager )
        {
            CaptureFieldComponent* const pField = static_cast<CaptureFieldComponent*>( sceneManager.resolveComponent( self ) );
            if ( pField != nullptr )
                pField->step( sceneManager );
        } );
    }

    void CaptureFieldComponent::onWorldOriginShifted( const float3& delta )
    {
        for ( CaptureSeat& seat : _listSeat )
        {
            seat._position += delta;
        }
        _projectileSource.accessHeld().applyWorldOffset( delta );
        _projectileSource.accessReleased().applyWorldOffset( delta );
    }

    void CaptureFieldComponent::serializeState( StateIO& io )
    {
        const GameObjectManager* const pManager        = findManager();
        const bool                     bNothingHeld    = _listSeat.empty() && _projectileSource.accessReleased().getProjectiles().empty();
        const bool                     bNothingToCarry = io.isWriting() && bNothingHeld;
        if ( bNothingToCarry || pManager == nullptr )
            return;
        // 뜬 때와 되돌릴 때의 월드 원점이 다를 수 있다 — 자리는 절대로 싣는다.
        const WorldOrigin&        origin   = pManager->getWorldOrigin();
        vector<CaptureSeat>       listSeat = _listSeat;
        vector<CaptureBodyRecord> listRecord{ _bodySource.accessRecords() };
        ProjectileSimulation      held     = _projectileSource.accessHeld();
        ProjectileSimulation      released = _projectileSource.accessReleased();
        for ( CaptureSeat& seat : listSeat )
        {
            seat._position = origin.toAbsolute( seat._position );
        }
        held.applyWorldOffset( origin.toAbsolute( float3{} ) );
        released.applyWorldOffset( origin.toAbsolute( float3{} ) );
        io.header( CaptureFieldComponentInternal::kStateFormat );
        io.list( listSeat, []( StateIO& entryIO, CaptureSeat& seat )
        { CaptureFieldComponentInternal::serializeSeat( entryIO, seat ); } );
        io.list( listRecord, []( StateIO& entryIO, CaptureBodyRecord& record )
        { CaptureFieldComponentInternal::serializeRecord( entryIO, record ); } );
        io.value( held );
        io.value( released );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() == false )
            return;
        for ( CaptureSeat& seat : listSeat )
        {
            if ( io.check( seat._sourceIndex < kSourceCount ) == false )
                return;
            seat._position = origin.toLocal( seat._position );
        }
        held.applyWorldOffset( origin.toLocal( float3{} ) );
        released.applyWorldOffset( origin.toLocal( float3{} ) );
        _listSeat                          = std::move( listSeat );
        _bodySource.accessRecords()        = std::move( listRecord );
        _projectileSource.accessHeld()     = std::move( held );
        _projectileSource.accessReleased() = std::move( released );
    }

    bool CaptureFieldComponent::tryComputeFrame( float3& outCenter, float3& outAim ) const
    {
        const SceneComponent* const pScene = findOwnerScene();
        if ( pScene == nullptr )
            return false;
        outCenter = float3::transform( _anchorOffset, pScene->getWorldMatrix() );
        outAim    = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() ).normalize();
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
            for ( const CaptureTaken& taken : _listTakenScratch )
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
        for ( size_t index = 0; index < _listSeat.size(); )
        {
            CaptureSeat& seat = _listSeat[index];
            seat.advance( _listOrbitScratch, center, _orbitSpeed, constant::time::kDefaultFixedStepSeconds );
            const bool bGone    = getSource( seat._sourceIndex ).drive( manager, seat._key, seat._position ) == false;
            const bool bExpired = holdTime > 0.0f && seat._age >= holdTime;
            if ( bExpired && bGone == false )
                releaseSeat( manager, seat, _releaseMode );
            if ( bGone || bExpired )
                _listSeat.erase( _listSeat.begin() + static_cast<ptrdiff_t>( index ) );
            else
                ++index;
        }
        _heldCount = static_cast<int32>( _listSeat.size() );
        stepReleased( manager );
    }

    void CaptureFieldComponent::stepReleased( GameObjectManager& manager )
    {
        ProjectileSimulation& released = _projectileSource.accessReleased();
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
        for ( const ProjectileEvent& event : released.step( constant::time::kDefaultFixedStepSeconds, world ) )
        {
            _hitCount += static_cast<int32>( world.applyEvent( manager, getOwner(), event, CaptureFieldComponentInternal::getDamageKind() ) );
        }
    }
} // namespace sw
