#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Interface/IAbilityCueSink.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        constexpr float32 kFullCircleDegrees = 360.0f;
    } // namespace

    bool DefenseRules::load( const XMLNode& node, ValidationContext& context )
    {
        bool bValid = XMLFields::overlayProperties( node, *this, context );
        _listCue.clear();
        for ( XMLNode child = node.findChild( nullptr ); child.isValid(); child = child.findNextSibling( nullptr ) )
        {
            if ( child.isElement() == false )
                continue;
            if ( child.isNamed( "Parry" ) )
            {
                bValid = _parry.load( child, context ) && bValid;
            }
            else if ( child.isNamed( "JustGuard" ) )
            {
                bValid = _justGuard.load( child, context ) && bValid;
            }
            else if ( child.isNamed( "Cue" ) )
            {
                auto [cue, bCueRead] = XMLFields::readProperties<DefenseCueDef>( child, context );
                bValid               = bCueRead && bValid;
                _listCue.push_back( cue );
            }
            else
            {
                context.addError( "Defense.UnknownElement", "<Defense> takes only <Parry>, <JustGuard> and <Cue>, not <%#>", child.getName() );
                bValid = false;
            }
        }
        return bValid;
    }

    const DefenseCueDef* DefenseRules::findCue( DefenseType type ) const
    {
        return VectorUtil::findBy<&DefenseCueDef::_type>( _listCue, type );
    }

    void DefenseRules::presentCue( DefenseType type, const GameObjectManager& manager, const float3& position ) const
    {
        const DefenseCueDef* const pCue           = findCue( type );
        const bool                 bNothingToShow = pCue == nullptr || ( pCue->_prefab.empty() && pCue->_shake <= 0.0f );
        if ( bNothingToShow )
            return;
        IAbilityCueSink* const pCueSink = GameInstanceSubsystem::findSubsystem<IAbilityCueSink>();
        if ( pCueSink == nullptr )
            return;
        // 어빌리티 게임플레이 큐와 같은 연출 창구를 쓴다. 소리는 키트의 소리 줄이 낸다.
        AbilityCueDef presentation;
        presentation._prefab        = pCue->_prefab;
        presentation._shake         = pCue->_shake;
        presentation._shakeDuration = pCue->_shakeDuration;
        pCueSink->presentCue( manager, presentation, position );
    }

    void DefenseState::pressGuard( const DefenseRules& rules, float32 elapsed )
    {
        _sincePress = elapsed;
        _reflectSpan.start( Duration::fromSeconds( rules._reflectTime.toSecondsFloat32() * _windowScale ) );
    }

    void DefenseState::validateRead( ValidationContext& context ) const
    {
        if ( _sincePress.has_value() && ( *_sincePress >= 0.0f ) == false )
            context.addError( "defense press age is negative" );
    }

    void DefenseState::setModifiers( float32 windowScale, float32 guardCostScale )
    {
        _windowScale    = windowScale > 0.0f ? windowScale : 1.0f;
        _guardCostScale = guardCostScale >= 0.0f ? guardCostScale : 1.0f;
    }

    void DefenseState::update( const DefenseRules& rules, GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
        if ( _sincePress.has_value() )
        {
            *_sincePress += deltaTime;
            if ( *_sincePress > MathUtil::max( rules._parry.getEarliestWidth(), rules._justGuard.getEarliestWidth() ) * _windowScale )
                _sincePress.reset(); // 이보다 늦게 닿는 공격은 이 누름으로 받아낼 수 없다
        }
        (void)_reflectSpan.update( frameTime );
        (void)_riposteSpan.update( frameTime );
        (void)_brokenSpan.update( frameTime );
    }

    DefenseResult DefenseState::resolve( const DefenseRules& rules, const Attack& attack, RegenGauge* pGuardGauge )
    {
        DefenseResult result;
        if ( attack.isCountered() )
        {
            _riposteSpan.start( rules._riposteTime );
            result._type        = DefenseType::Countered;
            result._damageScale = 0.0f;
            result._poiseScale  = 0.0f;
            return result;
        }
        const AttackHeight height      = attack._height;
        const bool         bOverCrouch = _stance == DefenseStance::Crouching && ( height == AttackHeight::High || height == AttackHeight::Throw );
        if ( bOverCrouch )
        {
            result._type        = DefenseType::Evaded;
            result._damageScale = 0.0f;
            result._poiseScale  = 0.0f;
            return result;
        }
        // 360 도는 cos 이 반올림으로 -1 보다 커질 수 있어 따로 받는다.
        const bool bInArc    = rules._guardArc >= kFullCircleDegrees || attack._facingDot >= MathUtil::cos( MathUtil::toRadian( rules._guardArc * 0.5f ) );
        const bool bSameSide = rules._bDirectionalGuard == false || attack._direction == AttackDirection::None || attack._direction == _guardDirection;
        const bool bFront    = bInArc && bSameSide; // 받아낼 수 있는 쪽에서 온 공격
        // 창의 길이를 늘리는 배율은 누른 뒤 시간을 그만큼 줄여 센다(판정기는 카탈로그가 함께 쓰는 값이라 바꾸지 않는다).
        const float32             pressTime = _sincePress.has_value() ? -*_sincePress / _windowScale : 0.0f;
        const TimingJudge::Result parry     = _sincePress.has_value() && bFront ? rules._parry.judge( 0.0f, pressTime ) : TimingJudge::Result{};
        if ( parry.isHit() )
        {
            _sincePress.reset();
            _riposteSpan.start( rules._riposteTime );
            result._type        = DefenseType::Parried;
            result._grade       = parry._pWindow->_grade;
            result._damageScale = 0.0f;
            result._poiseScale  = 0.0f;
            return result;
        }

        const bool bStanceCovers = ( _stance == DefenseStance::Standing && ( height == AttackHeight::High || height == AttackHeight::Mid ) ) ||
                                   ( _stance == DefenseStance::Crouching && height == AttackHeight::Low );
        const bool bCovers       = bStanceCovers && bFront && attack._bUnblockable == SW_FALSE && _brokenSpan.isActive() == false;

        const bool                bJustAllowed = bFront && attack._bUnblockable == SW_FALSE && ( bCovers || rules._bJustGuardNeedsGuard == false );
        const TimingJudge::Result justGuard    = _sincePress.has_value() && bJustAllowed ? rules._justGuard.judge( 0.0f, pressTime ) : TimingJudge::Result{};
        if ( justGuard.isHit() )
        {
            _sincePress.reset();
            const float32 guardChip = bCovers && rules._bJustGuardNeedsGuard == false ? rules._guardChip : 1.0f;
            result._type            = DefenseType::JustBlocked;
            result._grade           = justGuard._pWindow->_grade;
            result._damageScale     = rules._justGuardChip * guardChip;
            result._poiseScale      = 0.0f;
            return result;
        }
        if ( bCovers == false )
            return result;

        const float32 damage   = attack._damage > 0.0f ? attack._damage : 0.0f; // 음수 비용은 가드를 깨고 NaN 은 게이지를 NaN 으로 만든다
        const float32 cost     = damage * rules._guardCost * _guardCostScale;
        const bool    bHasCost = pGuardGauge != nullptr && cost > 0.0f;
        if ( bHasCost && pGuardGauge->trySpend( cost ) == false )
        {
            (void)pGuardGauge->reduce( pGuardGauge->getValue() );
            _brokenSpan.start( rules._guardBreakTime );
            result._type = DefenseType::GuardBroken;
            return result;
        }
        result._type        = DefenseType::Blocked;
        result._damageScale = rules._guardChip;
        result._poiseScale  = rules._guardPoise;
        return result;
    }

    bool DefenseState::tryReflect( const DefenseRules& rules, ProjectileState& projectile, const float3& center, int32 team ) const
    {
        if ( _reflectSpan.isActive() == false || float3::isWithinDistance( projectile._position, center, rules._reflectRadius ) == false )
            return false;
        projectile.deflect( team, rules._reflectSpeed, rules._reflectDamage );
        return true;
    }

    float32 DefenseState::takeRiposte( const DefenseRules& rules )
    {
        if ( _riposteSpan.isActive() == false )
            return 1.0f;
        _riposteSpan.clear();
        return rules._riposteMultiplier;
    }
} // namespace sw
