#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/FlashbangComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Hit/CharacterRayHit.h"
#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickTurn.h"
#include "Engine/World/Physics/Smoke/SmokeHoleSubsystem.h"

#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Combat/FlashReactionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

namespace sw
{
    namespace
    {
        struct FlashbangComponentInternal
        {
            /** @brief 등지고 서도 남는 빛(주변 반사)과, 다 눈부시는 · 가장 덜 눈부시는 시선 각의 코사인입니다. */
            static constexpr float32 kBehindFactor = 0.15f;
            static constexpr float32 kFacingCos    = 0.7f;
            static constexpr float32 kBehindCos    = -0.3f;
            static constexpr float32 kWallFactor   = 0.5f;
            /** @brief 섬광탄 자신의 몸을 벽으로 세지 않게 광선을 앞에서 끊는 길이입니다. */
            static constexpr float32 kBodyClearance = 0.3f;

            static float32 computeDistanceFactor( float32 distance, float32 fullRadius, float32 maxRadius )
            {
                if ( distance >= maxRadius )
                    return 0.0f;
                if ( distance <= fullRadius )
                    return 1.0f;
                return ( maxRadius - distance ) / ( maxRadius - fullRadius );
            }

            static const hashed_string& getCueName()
            {
                static const hashed_string s_name( "Explosion" );
                return s_name;
            }
        };
    } // namespace

    FlashbangComponent::FlashbangComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    float32 FlashbangComponent::computeScreenIntensity( float32 distance, float32 cosViewAngle, bool bBlocked, float32 transmittance, float32 fullRadius, float32 maxRadius )
    {
        using Internal = FlashbangComponentInternal;
        if ( bBlocked )
            return 0.0f;
        const float32 facing = MathUtil::saturate( ( cosViewAngle - Internal::kBehindCos ) / ( Internal::kFacingCos - Internal::kBehindCos ) );
        const float32 angle  = Internal::kBehindFactor + ( 1.0f - Internal::kBehindFactor ) * facing;
        return Internal::computeDistanceFactor( distance, fullRadius, maxRadius ) * angle * MathUtil::saturate( transmittance );
    }

    float32 FlashbangComponent::computeDeafness( float32 distance, bool bBlocked, float32 fullRadius, float32 maxRadius )
    {
        using Internal = FlashbangComponentInternal;
        return Internal::computeDistanceFactor( distance, fullRadius, maxRadius ) * ( bBlocked ? Internal::kWallFactor : 1.0f );
    }

    void FlashbangComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &FlashbangComponent::stepOnce );
    }

    void FlashbangComponent::stepOnce()
    {
        if ( _bExploded == SW_TRUE )
            return;
        if ( _fuseStepsLeft < 0 )
            _fuseStepsLeft = TickTurn::countIntervals( kTickInterval, _fuseTime, 1 );
        if ( --_fuseStepsLeft > 0 )
            return;
        _bExploded                        = SW_TRUE;
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        pManager->executeOrDeferPostTickOnComponent( *this, []( FlashbangComponent& self, GameObjectManager& manager )
        { self.detonate( manager ); } );
    }

    void FlashbangComponent::detonate( GameObjectManager& manager )
    {
        using Internal                = FlashbangComponentInternal;
        GameObject&           owner   = getOwner();
        const SceneComponent* pScene  = owner.getPrimarySceneComponent();
        const float3          center  = pScene != nullptr ? pScene->getWorldPosition() : float3{};
        const uint64          ownerID = owner.getObjectID();

        for ( FlashReactionComponent* pVictim : manager.getComponentRegistry().getAll<FlashReactionComponent>() )
        {
            const float3  eye      = pVictim->computeEyePosition();
            const float3  toFlash  = center - eye;
            const float32 distance = toFlash.getLength();
            if ( distance >= _maxRadius )
                continue;
            const float3    direction = distance > MathUtil::kEpsilon ? toFlash * ( 1.0f / distance ) : pVictim->computeViewForward();
            CharacterRayHit hit;
            const bool      bRayHit = distance > Internal::kBodyClearance &&
                                 CharacterRayHit::raycast3D( manager, eye, direction, distance - Internal::kBodyClearance, CharacterRayHit::kAllLayers,
                                                             pVictim->getOwner().getObjectID(), hit );
            const bool    bBlocked      = bRayHit && ( hit._pObject == nullptr || hit._pObject->getObjectID() != ownerID );
            const float32 transmittance = SmokeCloudComponent::computeTransmittance( manager, eye, center );
            pVictim->applyFlash( computeScreenIntensity( distance, direction.dot( pVictim->computeViewForward() ), bBlocked, transmittance, _fullRadius, _maxRadius ),
                                 computeDeafness( distance, bBlocked, _fullRadius, _maxRadius ) );
        }

        // 연막 구멍은 세기를 잰 뒤에 낸다 — 이 폭발이 낸 구멍은 다음 프레임부터 보인다.
        SmokeHoleSubsystem::addHole( manager, SmokeHole::makeBlast( center, _smokeRadius ) );
        CameraShakeRequest shake;
        shake._origin         = center;
        shake._sourceObjectID = ownerID;
        shake._amplitude      = _shakeAmplitude;
        shake._falloffRadius  = _maxRadius;
        manager.getCameraRegistry().getShakeChannel().broadcast( shake );
        if ( AIStimulusSourceComponent* pStimulus = owner.getComponent<AIStimulusSourceComponent>() )
            pStimulus->reportNoise( _noiseRadius );
        GimmickUtil::sendCue( owner, Internal::getCueName(), center, 1.0f );
        GimmickUtil::setBodyActive( owner, false, this );
    }
} // namespace sw
