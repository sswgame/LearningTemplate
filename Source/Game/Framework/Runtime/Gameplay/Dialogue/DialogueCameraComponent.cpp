#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueCameraComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

namespace sw
{
    DialogueCameraComponent::DialogueCameraComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void DialogueCameraComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 다른 컴포넌트(러너 · 디렉터)를 읽고 쓰므로 틱 뒤 게임 스레드에서 한다. 디렉터의 포즈 쓰기(PostPhysics 가 미룬 일)보다 먼저 돈다.
        context.deferPostTickOnComponent( *this, []( DialogueCameraComponent& camera, GameObjectManager& manager )
        { camera.update( manager ); } );
    }

    void DialogueCameraComponent::update( GameObjectManager& manager )
    {
        const DialogueRunnerComponent* pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        const DialogueRunnerState      state   = pRunner != nullptr ? pRunner->getState() : DialogueRunnerState::Idle;
        const bool                     bShown  = state == DialogueRunnerState::ShowingDialogue || state == DialogueRunnerState::WaitingForChoice;
        _framedSpeaker                         = 0;
        if ( bShown == false )
        {
            _side            = float3{};
            _currentSpeaker  = GameObjectHandle{};
            _previousSpeaker = GameObjectHandle{};
            return;
        }
        const uint32      speakerID = pRunner->getCurrentSpeakerID();
        const GameObject* pSpeaker  = pRunner->findSpeakerObject( speakerID );
        if ( pSpeaker == nullptr )
            return; // 지문 · 묶이지 않은 화자
        const bool bSameSpeaker = pSpeaker->getHandle() == _currentSpeaker;
        if ( bSameSpeaker == false )
        {
            _previousSpeaker = _currentSpeaker;
            _currentSpeaker  = pSpeaker->getHandle();
        }
        const GameObject*        pCounterpart    = findCounterpart( *pRunner, manager, *pSpeaker );
        CameraDirectorComponent* pDirector       = CameraDirectorComponent::findViewDirector( manager, _localPlayerIndex );
        const SceneComponent*    pSpeakerScene   = pSpeaker->getPrimarySceneComponent();
        const SceneComponent*    pListenerScene  = pCounterpart != nullptr ? pCounterpart->getPrimarySceneComponent() : nullptr;
        const bool               bMissingSubject = pDirector == nullptr || pSpeakerScene == nullptr || pListenerScene == nullptr;
        if ( bMissingSubject )
            return;
        const float3 lift{ 0.0f, _headHeight, 0.0f };
        const float3 speakerHead = pSpeakerScene->getWorldPosition() + lift;
        const float3 listener    = pListenerScene->getWorldPosition() + lift;
        const bool   bFirstShot  = _side.dot( _side ) <= MathUtil::kLooseEpsilon;
        if ( bFirstShot )
        {
            const SceneComponent* pViewScene = pDirector->getOwner().getPrimarySceneComponent();
            if ( pViewScene != nullptr )
                _side = pViewScene->getWorldPosition() - speakerHead;
        }
        CameraViewOverride shot{};
        if ( tryComputeShot( speakerHead, listener, _side, shot ) == false )
            return;
        pDirector->requestViewOverride( shot );
        _framedSpeaker = speakerID;
    }

    const GameObject* DialogueCameraComponent::findCounterpart( const DialogueRunnerComponent& runner, const GameObjectManager& manager, const GameObject& speaker ) const
    {
        const GameObject* pPrevious = _previousSpeaker.isValid() ? manager.resolveGameObject( _previousSpeaker ) : nullptr;
        if ( pPrevious != nullptr )
            return pPrevious;
        for ( const DialogueSpeaker& entry : runner.getGraph()._listSpeaker )
        {
            const GameObject* pOther = runner.findSpeakerObject( entry._id );
            if ( pOther != nullptr && pOther != &speaker )
                return pOther;
        }
        const GameObject* pListener = _listener.isValid() ? manager.resolveGameObject( _listener ) : nullptr;
        return pListener != &speaker ? pListener : nullptr;
    }

    bool DialogueCameraComponent::tryComputeShot( const float3& speakerHead, const float3& listenerHead, float3& inoutSide, CameraViewOverride& outShot ) const
    {
        float3 forward = speakerHead - listenerHead;
        forward._y     = 0.0f;
        if ( forward.dot( forward ) <= MathUtil::kLooseEpsilon )
            return false;
        forward      = forward.normalized();
        float3 right = float3{ 0.0f, 1.0f, 0.0f }.cross( forward );
        if ( right.dot( inoutSide ) < 0.0f )
            right = right * -1.0f;
        inoutSide = right;

        const float3 position  = speakerHead - forward * _distance + right * _shoulderOffset;
        const float3 direction = ( speakerHead - position ).normalized();
        outShot._position      = position;
        outShot._euler         = float3{ -MathUtil::asin( MathUtil::clamp( direction._y, -1.0f, 1.0f ) ), OrientationUtil::computeYaw( direction ), 0.0f };
        outShot._fieldOfViewY  = _fieldOfView.radians();
        outShot._farPlane      = _farPlane;
        return true;
    }
} // namespace sw
