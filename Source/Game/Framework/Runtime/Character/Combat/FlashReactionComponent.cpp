#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/FlashReactionComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        struct FlashReactionComponentInternal
        {
            /** @brief 섬광이 다 걷히기까지 가운데 옅어지는 몫(뒤쪽 비율)입니다. */
            static constexpr float32 kFadeShare = 0.5f;
            /** @brief 다 눈멀었을 때의 화면(백화 · 바랜 잔상)의 기본값입니다. */
            static constexpr float32 kWhiteoutExposure   = 8.0f;
            static constexpr float32 kWhiteoutBloom      = 3.0f;
            static constexpr float32 kWhiteoutSaturation = 0.3f;
            /** @brief 느리게 휘청이는 흔들림(rad/s)과 그 회전 몫(rad/m)입니다. */
            static constexpr float32 kShakeFrequency     = 9.0f;
            static constexpr float32 kShakeRotationScale = 0.2f;

            /** @brief 남은 시간 @p left 의 세기입니다 — 앞 절반은 @p peak, 뒤 절반은 0 까지 줄어든다. */
            static float32 computeValue( float32 peak, float32 left, Duration duration )
            {
                const float32 fade = peak * duration.toSecondsFloat32() * kFadeShare;
                return fade > 0.0f ? peak * MathUtil::saturate( left / fade ) : 0.0f;
            }

            /** @brief 지금보다 센 섬광만 남은 것을 바꿉니다. */
            static void raise( float32 intensity, Duration duration, float32 current, float32& inoutPeak, float32& inoutLeft )
            {
                const float32 value = MathUtil::saturate( intensity );
                if ( value <= current )
                    return;
                inoutPeak = value;
                inoutLeft = value * duration.toSecondsFloat32();
            }

            static const hashed_string& getSnapshotName()
            {
                static const hashed_string s_name( "Flashbang" );
                return s_name;
            }
        };
    } // namespace

    FlashReactionComponent::FlashReactionComponent( GameObject& owner )
        : Component{ owner }
    {
        _whiteout._exposureCompensation = FlashReactionComponentInternal::kWhiteoutExposure;
        _whiteout._bloomScale           = FlashReactionComponentInternal::kWhiteoutBloom;
        _whiteout._saturation           = FlashReactionComponentInternal::kWhiteoutSaturation;
    }

    void FlashReactionComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &FlashReactionComponent::stepOnce );
        const bool bAffected = _blindness > 0.0f || _deafness > 0.0f;
        if ( _bPresented == SW_TRUE || bAffected )
        {
            context.deferPostTickOnComponent( *this, []( FlashReactionComponent& self, GameObjectManager& manager )
            { self.present( manager ); } );
        }
    }

    void FlashReactionComponent::onEndPlay()
    {
        _blindLeft = 0.0f;
        _deafLeft  = 0.0f;
        refreshValues();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr && _bPresented == SW_TRUE )
            present( *pManager );
        Component::onEndPlay();
    }

    SpawnStateReset FlashReactionComponent::resetToSpawnState()
    {
        _blindLeft = 0.0f;
        _blindPeak = 0.0f;
        _deafLeft  = 0.0f;
        _deafPeak  = 0.0f;
        refreshValues();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr && _bPresented == SW_TRUE )
            present( *pManager );
        _bShakePending = SW_FALSE;
        return SpawnStateReset::Reset;
    }

    void FlashReactionComponent::applyFlash( float32 screenIntensity, float32 deafness )
    {
        FlashReactionComponentInternal::raise( screenIntensity, _blindDuration, _blindness, _blindPeak, _blindLeft );
        FlashReactionComponentInternal::raise( deafness, _deafDuration, _deafness, _deafPeak, _deafLeft );
        refreshValues();
        _bShakePending = ( _blindness > 0.0f || _deafness > 0.0f ) ? SW_TRUE : SW_FALSE;
    }

    void FlashReactionComponent::stepOnce()
    {
        const float32 step = kTickInterval.toSecondsFloat32();
        _blindLeft         = MathUtil::max( _blindLeft - step, 0.0f );
        _deafLeft          = MathUtil::max( _deafLeft - step, 0.0f );
        refreshValues();
    }

    void FlashReactionComponent::refreshValues()
    {
        _blindness    = FlashReactionComponentInternal::computeValue( _blindPeak, _blindLeft, _blindDuration );
        _deafness     = FlashReactionComponentInternal::computeValue( _deafPeak, _deafLeft, _deafDuration );
        _screenWeight = _blindness * MathUtil::saturate( CameraUserSettingVariables::read()._flashIntensityScale );
    }

    float3 FlashReactionComponent::computeEyePosition() const
    {
        const SceneComponent* pScene = findOwnerScene();
        float3                eye    = pScene != nullptr ? pScene->getWorldPosition() : float3{};
        eye._y += _eyeHeight;
        return eye;
    }

    float3 FlashReactionComponent::computeViewForward() const
    {
        // shortcut: 수평 방향만 본다(AI 감각과 같다). 고개를 숙여 피하는 판정이 필요하면 조종 피치를 더한다.
        if ( const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>() )
        {
            const float32 yaw = pPawn->getIntent()._controlYaw;
            return OrientationUtil::computeForward( yaw );
        }
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            return float3{ 0.0f, 0.0f, 1.0f };
        const float4x4 world = pScene->getWorldMatrix();
        return float3{ world._31, 0.0f, world._33 };
    }

    void FlashReactionComponent::applyTo( AIPerception& perception, const GameObject& object )
    {
        const FlashReactionComponent* pFlash = object.getComponent<FlashReactionComponent>();
        perception.setSenseBlock( pFlash != nullptr && pFlash->isBlinded(), pFlash != nullptr && pFlash->isDeafened() );
    }

    void FlashReactionComponent::present( GameObjectManager& manager )
    {
        const GameObjectHandle owner      = getOwner().getHandle();
        bool                   bLocalView = false;
        // 흔들림은 맞은 세기에 비례하고 남은 시간 동안 줄어든다(충격은 남은 비율로 감쇠한다). 벽 뒤 · 범위 밖이면 세기가 0 이라 흔들리지 않는다.
        CameraImpulseDef shake;
        shake._amplitude     = _shakeAmplitude * MathUtil::max( _blindness, _deafness );
        shake._duration      = Duration::fromSeconds( static_cast<float64>( MathUtil::max( _blindLeft, _deafLeft ) ) );
        shake._frequency     = FlashReactionComponentInternal::kShakeFrequency;
        shake._rotationScale = FlashReactionComponentInternal::kShakeRotationScale;
        for ( CameraDirectorComponent* pDirector : manager.getComponentRegistry().getAll<CameraDirectorComponent>() )
        {
            const bool bTarget = pDirector->getTarget() == owner;
            bLocalView         = bLocalView || bTarget;
            pDirector->setPostProcessOverlay( getHandle(), _whiteout, bTarget ? _screenWeight : 0.0f );
            if ( bTarget && _bShakePending == SW_TRUE )
                pDirector->addImpulse( shake, float3{} ); // 거리 감쇠 없음
        }
        _bShakePending = SW_FALSE;
        // 소리는 화면을 가진 오브젝트(로컬 플레이어)만 먹먹해진다.
        // 걸었던 스냅샷은 카메라가 다른 대상으로 옮겨 가도 0 으로 한 번 푼다.
        const float32 soundIntensity = bLocalView ? _deafness : 0.0f;
        const bool    bDriveSound    = soundIntensity > 0.0f || _bSoundApplied == SW_TRUE;
        ISoundPlayer* pSound         = bDriveSound ? GameInstanceSubsystem::findSubsystem<ISoundPlayer>() : nullptr;
        if ( pSound != nullptr )
        {
            pSound->setSnapshotIntensity( FlashReactionComponentInternal::getSnapshotName(), soundIntensity );
            _bSoundApplied = soundIntensity > 0.0f ? SW_TRUE : SW_FALSE;
        }
        _bPresented = ( _screenWeight > 0.0f || _deafness > 0.0f || _bSoundApplied == SW_TRUE ) ? SW_TRUE : SW_FALSE;
    }
} // namespace sw
