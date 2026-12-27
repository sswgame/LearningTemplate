#include "pch.h"

#include "Game/Samples/Hub/Client/Dev/StressTestMoverComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Samples/Hub/Client/Dev/StressTestSceneSettings.h"

namespace sw
{
    StressTestMoverComponent::StressTestMoverComponent( GameObject& owner )
        : Component{ owner }
        , _target{}
        , _basePosition{ 0.0f, 0.0f, 0.0f }
        , _phase{ 0.0f }
        , _elapsed{ 0.0f }
        , _waveHeight{ 0.0f }
        , _waveScaleMin{ 0.0f }
        , _waveScaleRange{ 0.0f }
        , _bWritesTransform{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void StressTestMoverComponent::setTarget( SceneComponent* pTarget, const float3& basePosition, float32 phase, const StressTestSceneSettings& settings, bool bWritesTransform )
    {
        _target = SceneTransformSlotRef{};
        if ( pTarget != nullptr )
            _target.link( *pTarget );
        _basePosition     = basePosition;
        _phase            = phase;
        _waveHeight       = settings._waveHeight;
        _waveScaleMin     = settings._waveScaleMin;
        _waveScaleRange   = settings._waveScaleRange;
        _bWritesTransform = bWritesTransform ? SW_TRUE : SW_FALSE;
    }

    void StressTestMoverComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _elapsed += context.getDeltaTime().count();
        if ( _bWritesTransform == SW_FALSE )
            return;

        // StressTestScene::update 의 배치 쓰기와 같은 사인파입니다. 두 경로가 같은 이미지를 만들어야 비교할 수 있습니다.
        const float32 wave  = MathUtil::sin( _elapsed + _phase );
        const float32 scale = _waveScaleMin + _waveScaleRange * MathUtil::abs( wave );
        _target.setZeroOriginPosition( float3{ _basePosition._x, wave * _waveHeight, _basePosition._z } );
        _target.setLocalScale( float3{ scale, scale, scale } );
    }
} // namespace sw
