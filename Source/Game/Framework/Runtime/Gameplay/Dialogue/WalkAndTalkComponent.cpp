#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/WalkAndTalkComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/UI/Interface/ISubtitleSink.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

namespace sw
{
    WalkAndTalkComponent::WalkAndTalkComponent( GameObject& owner )
        : Component{ owner }
        , _stepSeconds{ 0.0f }
    {
    }

    void WalkAndTalkComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _stepSeconds = context.getDeltaTime().count(); // 틱 뒤 일은 캡처할 수 없다
        context.deferPostTickOnComponent( *this, []( WalkAndTalkComponent& walker )
        { walker.step(); } );
    }

    float32 WalkAndTalkComponent::computeNextDistance( float32 distance, float32 speed, float32 stepSeconds, float32 listenerDistance, float32 waitDistance, float32 length )
    {
        const bool bWait = waitDistance > 0.0f && listenerDistance > waitDistance;
        if ( bWait )
            return distance;
        return MathUtil::min( distance + speed * stepSeconds, length );
    }

    const SplinePath* WalkAndTalkComponent::findWorldPath() const
    {
        const GameObjectManager* const pManager    = findManager();
        const GameObject* const        pPathObject = pManager != nullptr && _path.isValid() ? pManager->resolveGameObject( _path ) : nullptr;
        const SplineComponent* const   pSpline     = pPathObject != nullptr ? pPathObject->getComponent<SplineComponent>() : nullptr;
        return pSpline != nullptr && pSpline->getWorldPath().isValid() ? &pSpline->getWorldPath() : nullptr;
    }

    bool WalkAndTalkComponent::hasArrived() const
    {
        const SplinePath* const pPath = findWorldPath();
        return pPath != nullptr && _distance >= pPath->getLength();
    }

    void WalkAndTalkComponent::restart()
    {
        _distance = 0.0f;
        _nextLine = 0;
    }

    void WalkAndTalkComponent::step()
    {
        GameObjectManager* const pManager = findMutableManager();
        SceneComponent* const    pSelf    = getOwner().getPrimarySceneComponent();
        const SplinePath* const  pPath    = findWorldPath();
        const bool               bCannot  = pManager == nullptr || pSelf == nullptr || pPath == nullptr;
        if ( bCannot )
            return;
        float32           listenerDistance = 0.0f;
        GameObject* const pListener        = _listener.isValid() ? pManager->resolveGameObject( _listener ) : nullptr;
        if ( pListener != nullptr && pListener->getPrimarySceneComponent() != nullptr )
            listenerDistance = float3::getDistance( pSelf->getWorldPosition(), pListener->getPrimarySceneComponent()->getWorldPosition() );

        _distance                       = computeNextDistance( _distance, _speed, _stepSeconds, listenerDistance, _waitDistance, pPath->getLength() );
        const SplinePath::Sample sample = pPath->sampleAtDistance( _distance );
        pSelf->setLocalPosition( sample._position );
        pSelf->setLocalRotation( OrientationUtil::computeEulerFromForwardUp( sample._tangent, float3{ 0.0f, 1.0f, 0.0f } ) );

        const bool bLineDue = _nextLine < static_cast<uint32>( _listLine.size() ) && _distance >= static_cast<float32>( _nextLine ) * _lineSpacing;
        if ( bLineDue == false )
            return;
        if ( ISubtitleSink* const pSink = GameInstanceSubsystem::findSubsystem<ISubtitleSink>() )
            (void)pSink->postSubtitle( _speaker, _listLine[_nextLine], Duration::zero() );
        ++_nextLine;
    }
} // namespace sw
