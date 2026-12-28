#include "pch.h"

#include "Game/Framework/Runtime/World/Lifetime/FadeOutComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/2D/SpriteComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/World/Lifetime/LifeSpanUtil.h"

namespace sw
{
    void FadeOutComponent::onBeginPlay()
    {
        Component::onBeginPlay();

        GameObject& owner = getOwner();

        // 흐른 시간이 있으면 페이드 중에 다시 읽은 상태다 — 타이머 · 알파 · 기준을 그대로 이어 간다. 스프라이트 알파는 이미 흐려져 있어
        // 기준으로 다시 잡으면 안 된다.
        const bool bResumingFade = _currentTimer > 0.0f;
        if ( bResumingFade == false )
        {
            _currentTimer = 0.0f;
            _currentAlpha = 1.0f;
            _baseAlphaList.clear();
            // 기준은 시작할 때의 알파다 — 반투명으로 만든 이펙트가 흐려지기 시작할 때 불투명으로 튀지 않게.
            owner.forEachComponentOfType<SpriteComponent>( [this]( SpriteComponent* pSprite )
            { _baseAlphaList.push_back( pSprite->getTint()._a ); } );
        }
        applyAlphaToSprites();
    }

    void FadeOutComponent::onTick( TickContext& context )
    {
        Component::onTick( context );

        const bool bExpired = LifeSpanUtil::advance( _currentTimer, _duration, context.getDeltaTime().count() );
        if ( _duration <= Duration::zero() )
            return;
        _currentAlpha = LifeSpanUtil::computeFade( _currentTimer, _duration );
        if ( bExpired )
        {
            // 병렬 틱은 삭제 표시를 세우지 않는다(남의 조회가 스레드 순서에 달린다) — 같은 프레임의 틱 뒤에 지운다. 그 사이 지워졌으면 부르지 않는다.
            context.deferPostTickOnComponent( *this, []( FadeOutComponent& fade, GameObjectManager& manager )
            { manager.destroyGameObject( &fade.getOwner() ); } );
        }
        // 같은 오브젝트의 스프라이트라 같은 워커가 쓴다(오브젝트 단위 틱). 색은 GPU 인스턴스로 가고 배치는 그대로다.
        applyAlphaToSprites();
    }

    void FadeOutComponent::setCurrentAlpha( float32 alpha )
    {
        _currentAlpha = alpha;
        applyAlphaToSprites();
    }

    void FadeOutComponent::applyAlphaToSprites()
    {
        const GameObject& owner       = getOwner();
        const float32     fade        = MathUtil::saturate( _currentAlpha );
        size_t            spriteIndex = 0;
        owner.forEachComponentOfType<SpriteComponent>( [this, fade, &spriteIndex]( SpriteComponent* pSprite )
        {
            const float32 baseAlpha = ( spriteIndex < _baseAlphaList.size() ) ? _baseAlphaList[spriteIndex] : 1.0f;
            ++spriteIndex;
            SRGBColor tint = pSprite->getTint();
            tint._a        = baseAlpha * fade;
            pSprite->setTint( tint );
        } );
    }
} // namespace sw
