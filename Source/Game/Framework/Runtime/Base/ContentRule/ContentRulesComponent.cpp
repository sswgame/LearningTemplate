#include "pch.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Platform/Input/Devices/MicrophoneDevice.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Condition/IGameFlagsOwner.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleCatalog.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<ContentRulesComponent> s_contentRulesStateRegistration{ "ContentRulesComponent" };
    } // namespace

    ContentRulesComponent::ContentRulesComponent( GameObject& owner )
        : Component{ owner }
        , _bRoomDraft{ SW_FALSE }
    {
        setCanEverTick( true );
    }

    ContentRulesComponent::~ContentRulesComponent() = default;

    void ContentRulesComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _catalog.empty() )
            return;
        if ( _listRule.empty() == false )
            SW_LOG_ERROR_ID( "ContentRules.TwoRuleSources", "'%#' declares inline rules and a rule catalog - the inline rules are not used", getOwner().getName().c_str() );
        _pCatalog = _catalog.acquire(); // 읽지 못하면 캐시가 오류를 남기고 이 컴포넌트는 인라인 선언을 본다
    }

    const vector<ContentRuleDef>& ContentRulesComponent::getRules() const
    {
        return _pCatalog != nullptr ? _pCatalog->getAll() : _listRule;
    }

    void ContentRulesComponent::resetRules()
    {
        if ( hasWorldAuthority() )
            _overrides.clear();
    }

    float32 ContentRulesComponent::computeDifficultyScale( const GameObjectManager* pManager, const vector<float32>& listScale )
    {
        static const hashed_string s_difficultyRule( "difficulty" );
        const optional<int32>      difficulty = readRule( pManager, s_difficultyRule );
        if ( difficulty.has_value() == false || listScale.empty() )
            return 1.0f;
        return listScale[static_cast<size_t>( MathUtil::clamp( *difficulty, 0, static_cast<int32>( listScale.size() ) - 1 ) )];
    }

    void ContentRulesComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 플래그 쓰기는 병렬 틱 밖에서 한다. 클라이언트도 복제로 받은 값을 같은 길로 플래그에 옮긴다(값이 같으면 플래그는 바뀌지 않는다).
        context.deferPostTickOnComponent( *this, []( ContentRulesComponent& component )
        { component.mirrorFlags(); } );
    }

    void ContentRulesComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }

    optional<int32> ContentRulesComponent::readRule( const GameObjectManager* pManager, const hashed_string& id )
    {
        if ( pManager != nullptr )
        {
            for ( const ContentRulesComponent* const pRules : pManager->getComponentRegistry().getAll<ContentRulesComponent>() )
            {
                const ContentRuleDef* const pDef = pRules->isRoomDraft() ? nullptr : pRules->findRule( id );
                if ( pDef != nullptr )
                    return pRules->getEffectiveValue( *pDef );
            }
        }
        // 씬이 선언하지 않은 규칙(등급 표)은 기기의 연령 기록이 정한다
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        return pRating != nullptr ? pRating->readRule( id ) : nullopt;
    }

    int32 ContentRulesComponent::getEffectiveValue( const ContentRuleDef& rule ) const
    {
        return rule.limitValue( getChosenValue( rule ), ContentRatingSubsystem::computeRuleAge( rule ) );
    }

    int32 ContentRulesComponent::getAllowedAge() const
    {
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        return pRating != nullptr ? pRating->getAllowedAge() : MathUtil::kMaxInt32;
    }

    bool ContentRulesComponent::isRuleOn( const GameObjectManager* pManager, const hashed_string& id )
    {
        const optional<int32> value = readRule( pManager, id );
        return value.has_value() == false || *value != 0;
    }

    bool ContentRulesComponent::isBloodShown( const GameObjectManager* pManager )
    {
        static const hashed_string s_bloodRule( "content.blood" );
        return isRuleOn( pManager, s_bloodRule );
    }

    bool ContentRulesComponent::isMicrophoneAllowed( const GameObjectManager* pManager )
    {
        static const hashed_string s_microphoneRule( "content.microphone" );
        return readRule( pManager, s_microphoneRule ).value_or( 0 ) != 0;
    }

    bool ContentRulesComponent::canUseMicrophone( const GameObjectManager* pManager )
    {
        return MicrophoneDevice::hasConsent() && isMicrophoneAllowed( pManager );
    }

    const ContentRuleDef* ContentRulesComponent::findRule( const hashed_string& id ) const
    {
        for ( const ContentRuleDef& rule : getRules() )
        {
            if ( rule._id == id )
                return &rule;
        }
        return nullptr;
    }

    int32 ContentRulesComponent::getChosenValue( const ContentRuleDef& rule ) const
    {
        int32 chosen = rule._defaultValue;
        StringUtil::forEachToken( _overrides, ";", [&]( string_view entry )
        {
            const size_t equals = entry.find( '=' );
            if ( equals == string_view::npos || hashed_string( entry.substr( 0, equals ) ) != rule._id )
                return;
            int32 value = 0;
            if ( StringUtil::parseInt( entry.substr( equals + 1 ), value ) )
                chosen = value;
        } );
        return MathUtil::clamp( chosen, rule._minValue, rule._maxValue );
    }

    bool ContentRulesComponent::setRule( const hashed_string& id, int32 value )
    {
        const ContentRuleDef* const pDef = findRule( id );
        if ( pDef == nullptr || hasWorldAuthority() == false )
            return false;
        const bool bInRange = pDef->_minValue <= value && value <= pDef->_maxValue;
        if ( bInRange == false )
            return false;
        StringBuilder<constant::buffer::kMax4096> builder;
        for ( const ContentRuleDef& rule : getRules() )
        {
            const int32 chosen = rule._id == id ? value : getChosenValue( rule );
            if ( chosen != rule._defaultValue )
                builder.appendFormat( "%#=%#;", rule._id.c_str(), chosen );
        }
        _overrides = builder.toString();
        return true;
    }

    bool ContentRulesComponent::cycleRule( const hashed_string& id )
    {
        const ContentRuleDef* const pDef = findRule( id );
        if ( pDef == nullptr )
            return false;
        const int32 chosen = getChosenValue( *pDef );
        return setRule( id, chosen >= pDef->_maxValue ? pDef->_minValue : chosen + 1 );
    }

    int32 ContentRulesComponent::readValue( const hashed_string& id ) const
    {
        const ContentRuleDef* const pDef = findRule( id );
        return pDef != nullptr ? getEffectiveValue( *pDef ) : kNotDeclared;
    }

    bool ContentRulesComponent::hasWorldAuthority() const
    {
        const GameObjectManager* const pManager = getOwner().getManager();
        // 방 설정 초안은 이 클라이언트의 것이다 — 값은 매치 서버가 다시 검사한다.
        return _bRoomDraft || pManager == nullptr || GameplayAuthorityRule::hasAuthority( GameplayAuthority::Server, *pManager );
    }

    void ContentRulesComponent::mirrorFlags()
    {
        GameFlags* const pFlags = IGameFlagsOwner::findOpen( getOwner().getManager() );
        if ( pFlags == nullptr || _bRoomDraft )
            return;
        for ( const ContentRuleDef& rule : getRules() )
        {
            if ( rule._flag.isValid() )
                pFlags->setFlag( rule._flag, getEffectiveValue( rule ) );
        }
    }
} // namespace sw
