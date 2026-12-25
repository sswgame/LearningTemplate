#include "pch.h"

#include "Engine/Rendering/Visual/2D/SpriteFlashComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/2D/SpriteComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    SpriteFlashComponent::SpriteFlashComponent( GameObject& owner )
        : Component{ owner }
        , _bFlashOnBeginPlay{ SW_FALSE }
        , _bPlaying{ SW_FALSE }
    {
    }

    void SpriteFlashComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _bFlashOnBeginPlay == SW_TRUE )
            flash();
    }

    void SpriteFlashComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bPlaying == SW_FALSE )
            return;
        _elapsed += context.getDeltaTime().count();
        applyToSprites();
        _bPlaying = getAmount() > 0.0f ? SW_TRUE : SW_FALSE;
    }

    void SpriteFlashComponent::flash()
    {
        _elapsed  = 0.0f;
        _bPlaying = SW_TRUE;
        applyToSprites();
    }

    float32 SpriteFlashComponent::getAmount() const
    {
        return _bPlaying == SW_TRUE ? computeAmount( _elapsed, _duration ) : 0.0f;
    }

    float32 SpriteFlashComponent::computeAmount( float32 elapsed, Duration duration )
    {
        return duration > Duration::zero() ? MathUtil::saturate( 1.0f - elapsed / duration.toSecondsFloat32() ) : 1.0f;
    }

    void SpriteFlashComponent::applyToSprites() const
    {
        const float4 value{ _color._x, _color._y, _color._z, getAmount() };
        // 같은 오브젝트의 스프라이트라 같은 워커가 쓴다(오브젝트 단위 틱). 값이 같으면 `setCustomData` 가 더티를 찍지 않는다.
        getOwner().forEachComponentOfType<SpriteComponent>( [&value]( SpriteComponent* pSprite )
        { pSprite->setCustomData( 1u, value ); } );
    }
} // namespace sw
