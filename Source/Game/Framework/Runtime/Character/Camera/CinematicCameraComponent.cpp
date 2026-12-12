#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CinematicCameraComponent.h"

#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Sequencer/SequenceDiagnosticRegistry.h"
#include "Engine/Sequencer/SequencePlayerComponent.h"
#include "Engine/Sequencer/SequenceTimelineUtil.h"

#include "Game/Framework/Runtime/Base/Save/SaveLock.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"

namespace sw
{
    namespace
    {
        struct CinematicCameraComponentInternal
        {

            /**
             * @brief 컷씬 디버거의 시네마틱 카메라 해석입니다 — 플레이어 옆 시네마틱 컴포넌트가 아는 컷 카메라와, 플레이어 카메라 매니저의 실제 블렌드 진행량(가중치)입니다.
             * @details 엔진 시퀀서는 블렌드 시간만 알고 실제 섞임은 게임 프레임워크 카메라가 한다 — 그래서 이 키트가 제공자로 보탠다(`SW_SEQUENCE_DIAGNOSTIC`).
             */
            [[nodiscard]] static bool describeForSequenceDebugger( const SequencePlayerComponent& player, string& outText )
            {
                const GameObject*               pOwner     = player.getOwner();
                const CinematicCameraComponent* pCinematic = pOwner != nullptr ? pOwner->getComponent<CinematicCameraComponent>() : nullptr;
                const GameObjectManager*        pManager   = pOwner != nullptr ? pOwner->getManager() : nullptr;
                if ( pCinematic == nullptr || pManager == nullptr )
                    return false;
                const CameraManagerComponent*            pCameraManager = CameraManagerComponent::findForPlayer( *pManager, pCinematic->getLocalPlayerIndex() );
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "Cut camera: %#", pCinematic->describeCurrentCutCamera() );
                if ( pCameraManager != nullptr )
                    textBuilder.appendFormat( "\nPlayer camera blend: %# (weight %#)", pCameraManager->isBlending() ? "blending" : "settled", pCameraManager->getBlendWeight() );
                outText = string( textBuilder.view() );
                return true;
            }
        };
    } // namespace

    SW_SEQUENCE_DIAGNOSTIC( cinematicCamera, "Cinematic camera", &CinematicCameraComponentInternal::describeForSequenceDebugger );
} // namespace sw

namespace sw
{
    CinematicCameraComponent::CinematicCameraComponent()
        : _currentCutCamera{}
        , _signalSubscription{}
        , _pendingView{}
        , _saveBlock{}
    {
    }

    void CinematicCameraComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        GameObject*              pOwner  = getOwner();
        SequencePlayerComponent* pPlayer = pOwner != nullptr ? pOwner->getComponent<SequencePlayerComponent>() : nullptr;
        if ( pPlayer == nullptr )
        {
            SW_LOG_WARNING_ID( "CinematicCamera.CinematicCameraNoSequencePlayerComponent", "Cinematic camera on '%#' has no SequencePlayerComponent next to it - it hears nothing",
                               pOwner != nullptr ? pOwner->getName().c_str() : "?" );
            return;
        }
        _signalSubscription = pPlayer->registerCameraSignal(
            SW_DELEGATE_METHOD( OnSequenceCameraSignalDelegate, &CinematicCameraComponent::handleCameraSignal, this ) );
    }

    void CinematicCameraComponent::onEndPlay()
    {
        _signalSubscription.reset();
        _saveBlock.reset();
        _pendingView.reset();
        _currentCutCamera = GameObjectHandle{};
        Component::onEndPlay();
    }

    void CinematicCameraComponent::handleCameraSignal( const SequenceCameraSignal& signal )
    {
        switch ( signal._kind )
        {
            case SequenceCameraSignalKind::CutBegin:
            {
                applyCut( signal );
                break;
            }
            case SequenceCameraSignalKind::CinematicBegin:
            {
                beginCinematic( signal );
                break;
            }
            case SequenceCameraSignalKind::CinematicEnd:
            {
                endCinematic( signal );
                break;
            }
            case SequenceCameraSignalKind::CutPrewarm:
            {
                forwardPendingView( signal );
                break;
            }
            case SequenceCameraSignalKind::PlaybackEnd:
            {
                _pendingView.reset(); // 컷이 오기 전에 멈췄다 — 예고한 시점의 LOD 를 쥔 채 두지 않는다
                break;
            }
            case SequenceCameraSignalKind::Shake:
            {
                applyShake( signal );
                break;
            }
        }
    }

    string CinematicCameraComponent::describeCurrentCutCamera() const
    {
        const GameObject* const        pOwner   = getOwner();
        const GameObjectManager* const pManager = pOwner != nullptr && isCinematicActive() ? pOwner->getManager() : nullptr;
        const GameObject* const        pCut     = pManager != nullptr ? pManager->resolveGameObject( _currentCutCamera ) : nullptr;
        return pCut != nullptr ? string( pCut->getName().c_str() ) : string( "none" );
    }

    GameObject* CinematicCameraComponent::findSignalTarget( const SequenceCameraSignal& signal ) const
    {
        const GameObject*  pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        return pManager != nullptr ? pManager->resolveGameObject( signal._target ) : nullptr;
    }

    CameraDirectorComponent* CinematicCameraComponent::findDirector( const GameObject* pObject ) const
    {
        return pObject != nullptr ? pObject->getComponent<CameraDirectorComponent>() : nullptr;
    }

    CameraComponent* CinematicCameraComponent::findGameCamera() const
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        // 컷과 상관없이 레지스트리 규칙이 고르는 게임 카메라다(컷 카메라가 덮기 전과 덮은 뒤에 화면에 오는 카메라).
        return pManager != nullptr ? pManager->getCameraRegistry().selectCamera( CameraRole::Game ) : nullptr;
    }

    BlendCurveDef CinematicCameraComponent::makeCinematicBlend( Duration duration ) const
    {
        BlendCurveDef blend;
        SW_ASSERT( duration > Duration::zero() ); // 호출부가 0 이하(끊어 바꿈)를 먼저 걸러 보낸다. 0 으로 맞춰 컷으로 돌지 않는다
        blend._curve           = _cinematicBlendCurve;
        blend._durationSeconds = duration;
        return blend;
    }

    void CinematicCameraComponent::applyCut( const SequenceCameraSignal& signal )
    {
        GameObject* pTarget = findSignalTarget( signal );
        if ( pTarget == nullptr )
            return;
        const GameObject*        pOwner           = getOwner();
        const GameObjectManager* pManager         = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const GameObject*        pPrevious        = pManager != nullptr ? pManager->resolveGameObject( _currentCutCamera ) : nullptr;
        const CameraComponent*   pPreviousCamera  = pPrevious != nullptr ? pPrevious->getComponent<CameraComponent>() : nullptr;
        CameraDirectorComponent* pDirector        = findDirector( pTarget );
        const bool               bFromOtherCamera = pPreviousCamera != nullptr && pPrevious != pTarget;
        if ( pDirector != nullptr && signal._item._preset.empty() == false )
        {
            const hashed_string presetID( string_view{ signal._item._preset.c_str(), signal._item._preset.size() } );
            const bool          bActivated = pDirector->activatePreset( presetID );
            if ( bActivated == false )
            {
                SW_LOG_WARNING_ID( "CinematicCamera.SequenceCutAsksCamera", "Sequence cut '%#' asks for camera preset '%#' that '%#' does not have", signal._item._name.c_str(), signal._item._preset.c_str(),
                                   pTarget->getName().c_str() );
            }
            // 다른 카메라에서 넘어오면 그 화면에서 이 프리셋의 블렌드로 섞는다. 같은 카메라면 디렉터가 이미 지금 화면에서 섞는다. 컷이 블렌드 시간을 정했으면 그쪽이 이긴다(아래).
            const bool bCutFromOther = bActivated && bFromOtherCamera;
            if ( bCutFromOther && signal._blendSeconds <= Duration::zero() )
                pDirector->blendFromPose( CameraPose::makePoseFromCamera( *pPreviousCamera ), pDirector->getCatalog().getBlend( hashed_string{}, presetID ) );
        }
        // 컷 항목의 섞임(`SequenceTrackItem::_easeInFrames` · 곡선) — 앞 컷 화면에서 섞어 들어온다(언리얼 Camera Cut 섹션의 Ease In). 디렉터가 없는 컷 카메라는 섞을 수 없어 끊는다.
        const bool bCanBlend = pDirector != nullptr && bFromOtherCamera;
        if ( bCanBlend && signal._blendSeconds > Duration::zero() )
        {
            BlendCurveDef blend{};
            blend._curve           = signal._blendCurve;
            blend._durationSeconds = signal._blendSeconds;
            pDirector->blendFromPose( CameraPose::makePoseFromCamera( *pPreviousCamera ), blend );
        }
        _currentCutCamera = pTarget->getHandle();

        // 대기 뷰로 올려 둔 카메라가 이제 화면에 왔다 — 대기 뷰를 푼다.
        CameraManagerComponent* pCameraManager = pManager != nullptr ? CameraManagerComponent::findForPlayer( *pManager, _localPlayerIndex ) : nullptr;
        if ( pCameraManager != nullptr && pCameraManager->getPendingView()._camera == _currentCutCamera )
            _pendingView.reset();
    }

    void CinematicCameraComponent::beginCinematic( const SequenceCameraSignal& signal )
    {
        GameObject* pTarget = findSignalTarget( signal );
        if ( pTarget == nullptr )
            return;
        _currentCutCamera = pTarget->getHandle();
        // 연출 동안 세이브를 막는다(언리얼 · 유니티 게임도 컷신 중 세이브를 받지 않는다). 게임 인스턴스가 없는 씬(에디터 미리보기)에는 막을 세이브가 없다.
        if ( SaveLock* const pSaveLock = game::findSubsystem<SaveLock>() )
            _saveBlock = pSaveLock->block( "cinematic" );
        if ( signal._blendSeconds <= Duration::zero() )
            return;
        // 게임 카메라 화면에서 첫 컷으로 섞어 들어간다(언리얼 시퀀스 Blend In). 디렉터가 없는 컷 카메라는 섞을 수 없어 끊어 바꾼다.
        const CameraComponent*   pGameCamera          = findGameCamera();
        CameraDirectorComponent* pDirector            = findDirector( pTarget );
        const bool               bBlendFromGameCamera = pGameCamera != nullptr && pDirector != nullptr && pGameCamera->getOwner() != pTarget;
        if ( bBlendFromGameCamera )
            pDirector->blendFromPose( CameraPose::makePoseFromCamera( *pGameCamera ), makeCinematicBlend( signal._blendSeconds ) );
    }

    void CinematicCameraComponent::endCinematic( const SequenceCameraSignal& signal )
    {
        const GameObject*        pOwner     = getOwner();
        const GameObjectManager* pManager   = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const GameObject*        pLastCut   = pManager != nullptr ? pManager->resolveGameObject( _currentCutCamera ) : nullptr;
        const CameraComponent*   pCutCamera = pLastCut != nullptr ? pLastCut->getComponent<CameraComponent>() : nullptr;
        _currentCutCamera                   = GameObjectHandle{};
        _saveBlock.reset();
        if ( signal._blendSeconds <= Duration::zero() || pCutCamera == nullptr )
            return;
        // 마지막 컷 화면에서 게임 카메라로 섞어 나온다(언리얼 시퀀스 Blend Out). 게임 카메라를 움직이는 쪽(디렉터 · 카메라 매니저)이 섞는다.
        CameraComponent* pGameCamera = findGameCamera();
        GameObject*      pGameObject = pGameCamera != nullptr ? pGameCamera->getOwner() : nullptr;
        if ( pGameObject == nullptr || pGameObject == pLastCut )
            return;
        const CameraPose         from      = CameraPose::makePoseFromCamera( *pCutCamera );
        const BlendCurveDef      blend     = makeCinematicBlend( signal._blendSeconds );
        CameraDirectorComponent* pDirector = findDirector( pGameObject );
        if ( pDirector != nullptr )
        {
            pDirector->blendFromPose( from, blend );
            return;
        }
        CameraManagerComponent* pCameraManager = pGameObject->getComponent<CameraManagerComponent>();
        if ( pCameraManager != nullptr )
            pCameraManager->blendFromPose( from, blend );
    }

    void CinematicCameraComponent::forwardPendingView( const SequenceCameraSignal& signal )
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const GameObject*        pTarget  = findSignalTarget( signal );
        if ( pManager == nullptr || pTarget == nullptr )
            return;
        CameraManagerComponent* pCameraManager = CameraManagerComponent::findForPlayer( *pManager, _localPlayerIndex );
        if ( pCameraManager == nullptr )
            return;
        CameraPendingView view;
        view._camera       = pTarget->getHandle();
        view._secondsUntil = signal._secondsUntil;
        _pendingView       = pCameraManager->setPendingView( view );
    }

    void CinematicCameraComponent::applyShake( const SequenceCameraSignal& signal )
    {
        GameObject* pTarget = findSignalTarget( signal );
        if ( pTarget == nullptr )
            return;
        CameraImpulseDef impulse;
        impulse._amplitude                 = signal._item._amplitude;
        impulse._durationSeconds           = signal._durationSeconds;
        impulse._frequency                 = _shakeFrequency;
        const CameraComponent*   pCamera   = pTarget->getComponent<CameraComponent>();
        const float3             origin    = pCamera != nullptr ? pCamera->getWorldPosition() : float3{};
        CameraDirectorComponent* pDirector = findDirector( pTarget );
        if ( pDirector != nullptr )
        {
            pDirector->addImpulse( impulse, origin );
            return;
        }
        CameraManagerComponent* pCameraManager = pTarget->getComponent<CameraManagerComponent>();
        if ( pCameraManager != nullptr )
            pCameraManager->addImpulse( impulse, origin );
    }
} // namespace sw
