#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/SocialResponseComponent.h"

#include "Core/Math/Math.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/GoodsDisplayComponent.h"

namespace sw
{
    namespace
    {
        struct SocialResponseComponentInternal
        {
            static constexpr int32 kFriendlyMood = 20;  ///< 이상이면 반긴다
            static constexpr int32 kAnnoyedMood  = -20; ///< 이하면 언짢다
            static constexpr int32 kAngryMood    = -60; ///< 이하면 화났다
        };
    } // namespace

    SocialResponseComponent::SocialResponseComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void SocialResponseComponent::onStateApplied( bool bRestored )
    {
        Component::onStateApplied( bRestored );
        if ( bRestored )
            showReaction();
    }

    void SocialResponseComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        showReaction();
    }

    void SocialResponseComponent::respond( SocialVerb verb )
    {
        if ( verb == SocialVerb::Greet && hasMemory() )
        {
            showReaction(); // 기억하는 동안의 인사는 통하지 않는다
            return;
        }
        if ( verb == SocialVerb::Taunt || verb == SocialVerb::Provoke )
            _rememberEnd = findDay() + _rememberDays + 1;
        int32 change = 0;
        switch ( verb )
        {
            case SocialVerb::Greet:
                change = _greetChange;
                break;
            case SocialVerb::Taunt:
                change = _tauntChange;
                break;
            case SocialVerb::Calm:
                change = _calmChange;
                break;
            case SocialVerb::Provoke:
                change = _provokeChange;
                break;
            case SocialVerb::Count:
                return;
        }
        _mood = computeMood( _mood, verb, change );
        showReaction();
    }

    float32 SocialResponseComponent::computeAppearanceScore( float32 dirt, float32 blood, float32 presence ) const
    {
        return presence - dirt * _dirtWeight - blood * _bloodWeight;
    }

    void SocialResponseComponent::respondToAppearance( float32 dirt, float32 blood, float32 presence )
    {
        const float32 score = computeAppearanceScore( dirt, blood, presence );
        if ( score >= _welcomeScore )
            respond( SocialVerb::Greet );
        else if ( score <= _provokeScore )
            respond( SocialVerb::Provoke );
    }

    bool SocialResponseComponent::tryPersuade( float32 speech, float32 appearanceScore ) const
    {
        return getMoodState() != SocialMood::Angry && hasMemory() == false && speech + appearanceScore >= _persuadeDifficulty;
    }

    bool SocialResponseComponent::hasMemory() const
    {
        return isRememberedOn( _rememberEnd, findDay() );
    }

    int32 SocialResponseComponent::findDay() const
    {
        const GameStateComponent* const pWorld = GameStateComponent::findOpen( getOwner().getManager() );
        return pWorld != nullptr ? pWorld->getClock().getDay() : 0;
    }

    int32 SocialResponseComponent::computeMood( int32 mood, SocialVerb verb, int32 change )
    {
        const bool bBadMood = mood < 0;
        if ( verb == SocialVerb::Greet && bBadMood )
            return mood;
        if ( verb == SocialVerb::Calm )
            return bBadMood ? MathUtil::min( mood + change, 0 ) : mood;
        return MathUtil::clamp( mood + change, -kMaxMood, kMaxMood );
    }

    SocialMood SocialResponseComponent::computeState( int32 mood )
    {
        if ( mood >= SocialResponseComponentInternal::kFriendlyMood )
            return SocialMood::Friendly;
        if ( mood <= SocialResponseComponentInternal::kAngryMood )
            return SocialMood::Angry;
        return mood <= SocialResponseComponentInternal::kAnnoyedMood ? SocialMood::Annoyed : SocialMood::Neutral;
    }

    void SocialResponseComponent::showReaction()
    {
        GoodsDisplayComponent* pDisplay = getOwner().getComponent<GoodsDisplayComponent>();
        if ( pDisplay == nullptr )
            return;
        // 기억이 남은 동안은 기분이 풀려도 언짢은 표시를 보인다. 날이 지나 풀린 표시는 다음 행동 때 바뀐다.
        const bool       bHasMemory = getMoodState() == SocialMood::Neutral && hasMemory();
        const SocialMood shownMood  = bHasMemory ? SocialMood::Annoyed : getMoodState();
        ItemStackList    shown;
        switch ( shownMood )
        {
            case SocialMood::Friendly:
                (void)shown.addItem( hashed_string( "friendly" ), 1 );
                break;
            case SocialMood::Neutral:
                break;
            case SocialMood::Annoyed:
                (void)shown.addItem( hashed_string( "annoyed" ), 1 );
                break;
            case SocialMood::Angry:
                (void)shown.addItem( hashed_string( "angry" ), 1 );
                break;
        }
        pDisplay->setItems( shown );
    }
} // namespace sw
