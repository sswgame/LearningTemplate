#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/NoiseEmitterComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"

#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

namespace sw
{
    void NoiseEmitterComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 소리는 같은 오브젝트의 자극 원천이 AI 청각 색인에 건다 — 없으면 아무 AI 도 듣지 못하므로 조용히 넘기지 않는다.
        const GameObject& owner = getOwner();
        if ( owner.getComponent<AIStimulusSourceComponent>() == nullptr )
            SW_LOG_ERROR_ID( "NoiseEmitterComponent.NoStimulusSource", "Noise emitter '%#' has no AIStimulusSourceComponent on its object - AI cannot hear it", owner.getName().c_str() );
        // 올라섬 소리는 같은 오브젝트의 기믹 트리거가 센 겹친 것으로 낸다. 발소리 · 주기 소리만 내는 방출기는 트리거가 없어 묻지 않는다.
        if ( _bOnStep && owner.getComponent<GimmickTriggerComponent>() != nullptr )
            OccupantIndex::requireOverlapSensor( owner, "NoiseEmitterComponent" );
    }

    void NoiseEmitterComponent::emit( float32 radius )
    {
        _noiseRadius      = MathUtil::max( _noiseRadius, radius );
        GameObject& owner = getOwner();
        ++_emitCount;
        // AI 청각은 받는 쪽이 같은 오브젝트의 자극 원천 하나다 — 원천이 색인에 반경을 걸고 감각들이 색인을 묻는다(언리얼 `UAISense_Hearing::ReportNoiseEvent` 자리).
        AIStimulusSourceComponent* pStimulus = owner.getComponent<AIStimulusSourceComponent>();
        if ( pStimulus != nullptr )
            pStimulus->reportNoise( _noiseRadius );
        static const hashed_string s_noiseCue( "Noise" ); // 낼 때마다 intern 표를 찾지 않는다
        const SceneComponent*      pRoot = owner.getPrimarySceneComponent();
        GimmickUtil::sendCue( owner, s_noiseCue, pRoot != nullptr ? pRoot->getWorldPosition() : float3{}, radius );
    }

    void NoiseEmitterComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 지난 프레임에 낸 소리를 거둔다. 소리는 적어도 한 프레임 걸려 있어야 그 프레임에 생각하는 감각이 듣는다(한 프레임에 스텝이 여럿이어도).
        if ( _noiseRadius > 0.0f )
        {
            _noiseRadius                         = 0.0f;
            AIStimulusSourceComponent* pStimulus = getOwner().getComponent<AIStimulusSourceComponent>();
            if ( pStimulus != nullptr )
                pStimulus->clearNoise();
        }
        context.forEachStep( *this, &NoiseEmitterComponent::stepOnce );
    }

    void NoiseEmitterComponent::stepOnce()
    {
        ++_steps;
        if ( _interval > Duration::zero() && _steps % TickSchedule::computeIntervalCount( kTickInterval, _interval, 1 ) == 0 )
            emit( _radius );
        const GimmickTriggerComponent* pTrigger = getOwner().getComponent<GimmickTriggerComponent>();
        const int32                    count    = pTrigger != nullptr ? pTrigger->getOccupantCount() : 0;
        if ( _bOnStep && count > _lastOccupantCount )
            emit( _radius );
        _lastOccupantCount = count;
        if ( _radiusPerSpeed > 0.0f )
            stepStride();
    }

    void NoiseEmitterComponent::stepStride()
    {
        constexpr Duration kStrideDuration = Duration::fromSeconds( 0.5 ); // 걸음 두 번쯤 — 스텝마다 내면 연출 신호가 초당 60 번 난다
        if ( _steps % TickSchedule::computeIntervalCount( kTickInterval, kStrideDuration, 1 ) != 0 )
            return;
        const SceneComponent*    pRoot    = getOwner().getPrimarySceneComponent();
        const GameObjectManager* pManager = findManager();
        if ( pRoot == nullptr || pManager == nullptr )
            return;
        const float3 point = pManager->getWorldOrigin().toAbsolute( pRoot->getWorldPosition() );
        if ( _bHasStridePoint == SW_TRUE )
        {
            const float32 speed = float3{ point._x - _stridePoint._x, 0.0f, point._z - _stridePoint._z }.getLength() / kStrideDuration.toSecondsFloat32();
            if ( speed > _silentSpeed )
                emit( speed * _radiusPerSpeed );
        }
        _stridePoint     = point;
        _bHasStridePoint = SW_TRUE;
    }
} // namespace sw
