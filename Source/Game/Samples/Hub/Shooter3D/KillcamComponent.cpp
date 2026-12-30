#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/KillcamComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 이보다 짧은 뼈(손가락 · 소켓 본)는 그리지 않는다 — 트레이서 풀을 눈에 안 보이는 조각이 먹는다. */
        constexpr float32 kMinBoneLength = 0.08f;

        /** @brief @p body 의 뼈대 메시를 보이거나 숨깁니다. */
        void showXrayBody( const GameObject& body, bool bVisible )
        {
            body.forEachComponentOfType<SkeletalMeshComponent>( [bVisible]( SkeletalMeshComponent* pMesh )
            { pMesh->setVisible( bVisible ); } );
        }
    } // namespace

    KillcamComponent::KillcamComponent( GameObject& owner )
        : GameComponent{ owner }
        , _bPlaying{ SW_FALSE }
        , _reserved{ 0 }
        , _listShot{}
        , _playing{}
        , _pose{}
        , _elapsed{ 0.0f }
        , _wantedHit{ kNoHit }
        , _boneCount{ 0 }
        , _brokenCount{ 0 }
        , _hiddenBody{}
        , _cameraCut{}
    {
        _pose._phase = KillcamPhase::Done;
    }

    void KillcamComponent::onEndPlay()
    {
        skip();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            hideXray( *pManager );
        GameComponent::onEndPlay();
    }

    void KillcamComponent::onWorldOriginShifted( const float3& delta )
    {
        for ( KillcamShot& shot : _listShot )
        {
            shot.applyWorldOffset( delta );
        }
        _playing.applyWorldOffset( delta );
        _pose._position += delta;
        _pose._lookAt += delta;
        _pose._bullet += delta;
    }

    void KillcamComponent::onTick( TickContext& context )
    {
        GameComponent::onTick( context );
        if ( _bPlaying == SW_TRUE )
        {
            _elapsed += MathUtil::max( context.getDeltaTime().count(), 0.0f );
            _pose = KillcamShot::sample( _playing, _settings, _elapsed );
            applyPose();
            if ( _pose._phase == KillcamPhase::Done )
                skip();
        }
        updateXray( context ); // 건너뛴(`skip`) 뒤의 틱도 숨긴 몸을 되돌려야 하므로 재생 밖에서도 본다
    }

    void KillcamComponent::recordShot( const KillcamShot& shot )
    {
        VectorUtil::pushKeepingLast( _listShot, shot, _shotCapacity ); // 고정 용량 — 가장 오래된 발을 버린다
    }

    bool KillcamComponent::playLastKill()
    {
        for ( auto it = _listShot.rbegin(); it != _listShot.rend(); ++it )
        {
            if ( it->hasKill() )
                return play( *it );
        }
        return false;
    }

    bool KillcamComponent::play( const KillcamShot& shot )
    {
        CameraComponent*   pCamera  = getOwner().getComponent<CameraComponent>();
        GameObjectManager* pManager = findMutableManager();
        if ( pCamera == nullptr || pManager == nullptr )
        {
            SW_LOG_ERROR_ID( "Killcam.NoCamera", "Killcam on '%#' has no CameraComponent next to it - it cannot replay", getOwnerName().c_str() );
            return false;
        }
        _playing  = shot;
        _elapsed  = 0.0f;
        _bPlaying = SW_TRUE;
        _pose     = KillcamShot::sample( _playing, _settings, 0.0f );
        applyPose();
        pManager->getCameraRegistry().setCutCamera( _cameraCut, pCamera );
        SW_LOG_INFO_ID( "Killcam.Play", "Killcam replays a shot with %# hit(s) for %# s", _playing.getHits().size(), KillcamShot::computeDuration( _playing, _settings ).toSeconds() );
        return true;
    }

    void KillcamComponent::skip()
    {
        if ( _bPlaying == SW_FALSE )
            return;
        _bPlaying                         = SW_FALSE;
        _pose._phase                      = KillcamPhase::Done;
        const GameObjectManager* pManager = findManager();
        // 틱(재생 끝)에서도 부른다 — 씬의 컷 자리는 명령 버퍼로 틱 뒤에 놓는다.
        if ( pManager != nullptr )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( KillcamComponent& self )
            { self._cameraCut.reset(); } );
        }
    }

    KillcamComponent* KillcamComponent::findInScene( const GameObjectManager& manager )
    {
        return manager.getComponentRegistry().findUnique<KillcamComponent>(); // 씬에 하나 — 둘이면 오류로 기록하지 않는다(등록 순서로 고르지 않는다)
    }

    void KillcamComponent::applyPose()
    {
        CameraComponent* pCamera = getOwner().getComponent<CameraComponent>();
        if ( pCamera == nullptr )
            return;
        const float3 forward = ( _pose._lookAt - _pose._position ).normalizedOr( _playing.getDirection(), MathUtil::kEpsilon );
        pCamera->setWorldTransform( float4x4::makeWorld( _pose._position, forward, float3::Up ) );
    }

    void KillcamComponent::updateXray( TickContext& context )
    {
        const bool  bHolding = isPlaying() && _pose._phase == KillcamPhase::HitHold;
        const int32 wanted   = bHolding && GameplayUserSettingVariables::isGoreEnabled() ? _pose._hitIndex : kNoHit;
        if ( wanted == _wantedHit )
            return;
        _wantedHit = wanted;
        context.deferPostTickOnComponent( *this, []( KillcamComponent& self )
        { self.flushXray(); } );
    }

    void KillcamComponent::flushXray()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        hideXray( *pManager );
        const vector<KillcamHit>& listHit = _playing.getHits();
        const size_t              index   = static_cast<size_t>( _wantedHit );
        const bool                bShow   = _wantedHit != kNoHit && index < listHit.size() && listHit[index]._listBoneSegment.empty() == false;
        if ( bShow )
            showXray( *pManager, listHit[index] );
    }

    void KillcamComponent::showXray( GameObjectManager& manager, const KillcamHit& hit )
    {
        ShooterGameModeComponent* pGameMode = findMutableGameMode<ShooterGameModeComponent>( manager );
        if ( pGameMode == nullptr )
            return;
        const GameObject* pTarget = manager.resolveGameObject( hit._target );
        if ( pTarget != nullptr )
        {
            showXrayBody( *pTarget, false );
            _hiddenBody = hit._target;
        }
        const Duration        lifetime  = _settings._hitHold;
        const vector<float3>& listPoint = hit._listBoneSegment;
        const float3          exit      = hit._position + _playing.getDirection() * _breakDepth;
        for ( size_t index = 0; index + 1 < listPoint.size(); index += 2 )
        {
            const float3& from = listPoint[index];
            const float3& to   = listPoint[index + 1];
            if ( float3::getDistance( from, to ) < kMinBoneLength )
                continue;
            const bool bBroken = isBroken( hit._position, exit, from, to, _breakRadius );
            pGameMode->spawnTracer( from, to, _boneWidth, bBroken ? _brokenColor : _boneColor, lifetime );
            ++_boneCount;
            _brokenCount += bBroken ? 1 : 0;
        }
        for ( const KillcamOrgan& organ : _listOrgan )
        {
            if ( organ._zone == hit._zone )
                pGameMode->spawnEffect( hit._position, organ._radius * 2.0f, organ._color, lifetime ); // 구 메시의 배율은 지름이다
        }
    }

    void KillcamComponent::hideXray( GameObjectManager& manager )
    {
        const GameObject* pTarget = _hiddenBody.isValid() ? manager.resolveGameObject( _hiddenBody ) : nullptr;
        if ( pTarget != nullptr )
            showXrayBody( *pTarget, true );
        _hiddenBody  = GameObjectHandle{};
        _boneCount   = 0;
        _brokenCount = 0;
    }
} // namespace sw
