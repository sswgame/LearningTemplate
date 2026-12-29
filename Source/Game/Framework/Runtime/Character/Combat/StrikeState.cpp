#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool StrikeRules::load( const XMLNode& node, ValidationContext& context )
    {
        bool bValid = XMLFields::overlayProperties( node, *this, context );
        _listPart.clear();
        for ( XMLNode child = node.findChild( nullptr ); child.isValid(); child = child.findNextSibling( nullptr ) )
        {
            if ( child.isElement() == false )
                continue;
            if ( child.isNamed( "Part" ) == false )
            {
                context.addError( "Strike.UnknownElement", "<Strike> takes only <Part>, not <%#>", child.getName() );
                bValid = false;
                continue;
            }
            auto [part, bPartRead] = XMLFields::readProperties<BodyPartDef>( child, context );
            bValid                 = bPartRead && bValid;
            _listPart.push_back( part );
        }
        return bValid;
    }

    void StrikeState::reset( const StrikeRules& rules )
    {
        _listPart.clear();
        for ( const BodyPartDef& def : rules._listPart )
        {
            BodyPartState part;
            part._carvesLeft = def._carveTable.empty() ? 0 : def._carveCount;
            _listPart.push_back( part );
        }
        _executions = 0;
    }

    bool StrikeState::isCounter( const StrikeRules& rules, float32 secondsToImpact, bool bFront )
    {
        return bFront && rules._counterWindow > Duration::zero() && secondsToImpact <= rules._counterWindow.toSecondsFloat32();
    }

    StrikeResult StrikeState::plan( const StrikeRules& rules, const HealthStateMachine& health, const StrikeAttack& attack ) const
    {
        StrikeResult result;
        float32      damage = attack._damage > 0.0f ? attack._damage : 0.0f; // NaN 도 0 이다
        float32      poise  = attack._poiseDamage > 0.0f ? attack._poiseDamage : 0.0f;
        const bool   bHeavy = attack._bHeavy == SW_TRUE || attack._bCounter == SW_TRUE;
        float32      poiseScale{ 1.0f };

        for ( size_t index = 0; index < _listPart.size() && index < rules._listPart.size(); ++index )
        {
            const BodyPartDef&   def     = rules._listPart[index];
            const BodyPartState& part    = _listPart[index];
            const bool           bTarget = attack._aimedPart.has_value() ? static_cast<int32>( index ) == *attack._aimedPart : def._zone == attack._zone;
            if ( bTarget == false || part._bSevered == SW_TRUE )
                continue;
            result._partIndex = static_cast<int32>( index );
            damage *= def._damageScale;
            poiseScale *= def._poiseScale;
            if ( part._bBroken == SW_TRUE )
                damage *= def._brokenDamageScale;
            if ( bHeavy && part._bWounded == SW_TRUE )
            {
                damage *= def._woundDamageScale;
                result._bWoundBurst = SW_TRUE;
            }
            break;
        }
        if ( attack._bBack == SW_TRUE )
        {
            damage *= rules._backDamageScale;
            poiseScale *= rules._backPoiseScale;
        }
        if ( attack._bCounter == SW_TRUE )
        {
            damage *= rules._counterDamageScale;
            poiseScale *= rules._counterPoiseScale;
        }
        if ( health.isPoiseBroken() )
            damage *= rules._brokenDamageScale;
        poise *= poiseScale;
        if ( rules._bBreakNeedsHeavy && bHeavy == false )
            poise = MathUtil::min( poise, MathUtil::max( 0.0f, health.getPoise() - 1.0f ) );

        result._damage      = damage;
        result._poiseDamage = poise;
        return result;
    }

    StrikePartEvent StrikeState::record( const StrikeRules& rules, const StrikeResult& result, const StrikeAttack& attack, float32 healthDamage )
    {
        StrikePartEvent event;
        if ( result._partIndex.has_value() == false || ( healthDamage > 0.0f ) == false )
            return event;
        const size_t index = static_cast<size_t>( *result._partIndex );
        if ( index >= _listPart.size() || index >= rules._listPart.size() )
            return event;
        const BodyPartDef& def  = rules._listPart[index];
        BodyPartState&     part = _listPart[index];
        if ( result._bWoundBurst == SW_TRUE )
        {
            part._bWounded    = SW_FALSE;
            part._bWoundSpent = SW_TRUE;
        }
        part._damage += healthDamage;
        if ( attack._type == StrikeType::Slash )
            part._cutDamage += healthDamage;
        const bool bCanBreak = def._breakHealth > 0.0f && part._bBroken == SW_FALSE;
        if ( bCanBreak && part._damage >= def._breakHealth )
        {
            part._bBroken  = SW_TRUE;
            event._bBroken = SW_TRUE;
        }
        const bool bCanSever = def._severHealth > 0.0f && part._bSevered == SW_FALSE;
        if ( bCanSever && part._cutDamage >= def._severHealth )
        {
            part._bSevered  = SW_TRUE;
            event._bSevered = SW_TRUE;
        }
        const bool bCanWound = def._woundHealth > 0.0f && part._bWounded == SW_FALSE && part._bWoundSpent == SW_FALSE;
        if ( bCanWound && part._damage >= def._woundHealth )
        {
            part._bWounded  = SW_TRUE;
            event._bWounded = SW_TRUE;
        }
        return event;
    }

    bool StrikeState::tryExecute( const StrikeRules& rules, HealthStateMachine& health, const optional<int32>& instigatorID )
    {
        const bool bOpen = rules._executionMarks > 0 && health.isAlive() && health.isPoiseBroken() && health.shouldIgnoreDamage() == false;
        if ( bOpen == false )
            return false;
        ++_executions;
        if ( _executions >= rules._executionMarks )
            health.kill( instigatorID );
        else
            health.respawn(); // 다음 단계: 체력 · 게이지를 채우고 선다
        return true;
    }

    optional<int32> StrikeState::findWoundedPart( const StrikeRules& rules, HitZone zone ) const
    {
        for ( size_t index = 0; index < _listPart.size() && index < rules._listPart.size(); ++index )
        {
            if ( _listPart[index].isWoundOpen() && rules._listPart[index]._zone == zone )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    bool StrikeState::isZoneBroken( const StrikeRules& rules, HitZone zone ) const
    {
        for ( size_t index = 0; index < _listPart.size() && index < rules._listPart.size(); ++index )
        {
            if ( _listPart[index].isBrokenOrSevered() && rules._listPart[index]._zone == zone )
                return true;
        }
        return false;
    }

    optional<int32> StrikeState::findCarvePart( const StrikeRules& rules, bool bDead ) const
    {
        for ( size_t index = 0; index < _listPart.size() && index < rules._listPart.size(); ++index )
        {
            const bool bReachable = bDead || _listPart[index]._bSevered == SW_TRUE;
            if ( bReachable && _listPart[index]._carvesLeft > 0 )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    void StrikeState::consumeCarve( int32 partIndex )
    {
        const size_t index = static_cast<size_t>( partIndex );
        if ( index < _listPart.size() && _listPart[index]._carvesLeft > 0 )
            --_listPart[index]._carvesLeft;
    }
} // namespace sw
