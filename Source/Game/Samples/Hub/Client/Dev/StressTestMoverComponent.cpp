#include "pch.h"

#include "Game/Samples/Hub/Client/Dev/StressTestMoverComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    StressTestMoverComponent::StressTestMoverComponent( GameObject& owner )
        : Component{ owner }
        , _pTarget{ nullptr }
        , _basePosition{ 0.0f, 0.0f, 0.0f }
        , _phase{ 0.0f }
        , _elapsed{ 0.0f }
        , _bWritesTransform{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void StressTestMoverComponent::setTarget( SceneComponent* pTarget, const float3& basePosition, float32 phase, bool bWritesTransform )
    {
        _pTarget          = pTarget;
        _basePosition     = basePosition;
        _phase            = phase;
        _bWritesTransform = bWritesTransform ? SW_TRUE : SW_FALSE;
    }

    void StressTestMoverComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _elapsed += context.getDeltaTime().count();
        if ( _bWritesTransform == SW_FALSE || _pTarget == nullptr )
            return;

        // StressTestScene::update 의 배치 쓰기와 같은 사인파입니다. 두 경로가 같은 이미지를 만들어야 비교할 수 있습니다.
        const float32 wave  = MathUtil::sin( _elapsed + _phase );
        const float32 scale = 0.6f + 0.4f * MathUtil::abs( wave );
        _pTarget->setZeroOriginPosition( float3{ _basePosition._x, wave * 0.75f, _basePosition._z } );
        _pTarget->setLocalScale( float3{ scale, scale, scale } );
    }
} // namespace sw
