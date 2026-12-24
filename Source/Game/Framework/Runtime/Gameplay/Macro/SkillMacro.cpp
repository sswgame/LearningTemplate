#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Macro/SkillMacro.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct SkillMacroInternal
        {
            static constexpr const utf8* kSeparators = "|,=: ";

            static bool isPlainName( const hashed_string& name )
            {
                return name.empty() == false && name.view().find_first_of( kSeparators ) == string_view::npos;
            }

            static bool parseFloatValue( string_view value, float32& outValue ) { return StringUtil::parseFloat( value, outValue ); }

            /** @brief `step=` 뒤의 `Kind:id,키=값,…` 를 읽습니다. */
            static optional<MacroStep> parseStep( string_view text )
            {
                MacroStep step;
                bool      bValid  = true;
                bool      bAction = false;
                StringUtil::forEachToken( text, ",", [&]( string_view token )
                {
                    string_view key;
                    string_view value;
                    if ( bAction == false )
                    {
                        bAction = true;
                        if ( StringUtil::trySplitOnce( token, ':', key, value ) == false )
                        {
                            bValid = false;
                            return;
                        }
                        const optional<QuickSlotKind> kind = tryParseEnum<QuickSlotKind>( key );
                        bValid                             = kind.has_value() && value.empty() == false;
                        if ( bValid )
                            step._action = QuickSlotEntry{ *kind, hashed_string( value ) };
                        return;
                    }
                    if ( token == "target" )
                    {
                        step._bNeedsTarget = true;
                        return;
                    }
                    if ( StringUtil::trySplitOnce( token, '=', key, value ) == false )
                    {
                        bValid = false;
                        return;
                    }
                    float32 number = 0.0f;
                    if ( key == "res" )
                    {
                        string_view name;
                        string_view amount;
                        const bool  bRead = StringUtil::trySplitOnce( value, ':', name, amount ) && parseFloatValue( amount, number );
                        if ( bRead )
                        {
                            step._attribute    = hashed_string( name );
                            step._minAttribute = number;
                        }
                        bValid = bValid && bRead;
                        return;
                    }
                    const bool bNumber = parseFloatValue( value, number ) && number >= 0.0f;
                    if ( bNumber && key == "delay" )
                        step._delay = Duration::fromSeconds( number );
                    else if ( bNumber && key == "minhp" )
                        step._minHealthRatio = number;
                    else if ( bNumber && key == "maxhp" )
                        step._maxHealthRatio = number;
                    else
                        bValid = false;
                } );
                if ( bValid == false || bAction == false )
                    return nullopt;
                return step;
            }
        };
    } // namespace

    bool MacroStep::isMet( const IMacroActionSink& sink ) const
    {
        const bool bHealthCondition = _minHealthRatio > 0.0f || _maxHealthRatio < 1.0f;
        if ( bHealthCondition )
        {
            const optional<float32> ratio   = sink.getHealthRatio();
            const bool              bInside = ratio.has_value() && _minHealthRatio <= *ratio && *ratio <= _maxHealthRatio;
            if ( bInside == false )
                return false;
        }
        if ( _attribute.empty() == false )
        {
            const optional<float32> value = sink.getAttribute( _attribute );
            if ( value.has_value() == false || *value < _minAttribute )
                return false;
        }
        return _bNeedsTarget == false || sink.hasTarget();
    }

    bool SkillMacro::isValid( const MacroPolicy& policy ) const
    {
        const int32 count    = static_cast<int32>( _listStep.size() );
        const bool  bCountOk = 1 <= count && count <= policy._maxSteps;
        if ( SkillMacroInternal::isPlainName( _name ) == false || bCountOk == false )
            return false;
        for ( const MacroStep& step : _listStep )
        {
            const bool bAllowedKind = step._action._kind == QuickSlotKind::Item || step._action._kind == QuickSlotKind::Ability;
            if ( bAllowedKind == false || SkillMacroInternal::isPlainName( step._action._id ) == false )
                return false;
        }
        return true;
    }

    bool SkillMacro::addStep( const QuickSlotEntry& action, const MacroPolicy& policy )
    {
        const bool bAllowedKind = action._kind == QuickSlotKind::Item || action._kind == QuickSlotKind::Ability;
        const bool bHasRoom     = static_cast<int32>( _listStep.size() ) < policy._maxSteps;
        const bool bAccepted    = bAllowedKind && bHasRoom;
        if ( bAccepted == false || action.isEmpty() )
            return false;
        MacroStep step;
        step._action = action;
        step._delay  = policy._minDelay;
        _listStep.push_back( step );
        return true;
    }

    bool SkillMacro::removeStep( int32 index )
    {
        if ( hasStep( index ) == false )
            return false;
        _listStep.erase( _listStep.begin() + index );
        return true;
    }

    bool SkillMacro::moveStep( int32 index, int32 direction )
    {
        const int32 other = index + direction;
        if ( hasStep( index ) == false || hasStep( other ) == false )
            return false;
        const MacroStep moved                   = _listStep[static_cast<size_t>( index )];
        _listStep[static_cast<size_t>( index )] = _listStep[static_cast<size_t>( other )];
        _listStep[static_cast<size_t>( other )] = moved;
        return true;
    }

    bool SkillMacro::adjustDelay( int32 index, float32 deltaSeconds, const MacroPolicy& policy )
    {
        if ( hasStep( index ) == false )
            return false;
        MacroStep&    step    = _listStep[static_cast<size_t>( index )];
        const float32 minimum = policy._minDelay.toSecondsFloat32();
        const float32 wanted  = step._delay.toSecondsFloat32() + deltaSeconds;
        step._delay           = Duration::fromSeconds( wanted < minimum ? minimum : wanted );
        return true;
    }

    string SkillMacro::toText() const
    {
        string                                   text;
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "name=%#|mode=%#|repeat=%#|stop=%#", _name.c_str(), getEnumName( _mode ), _repeat, _stopHealthRatio );
        text.append( builder.view() );
        for ( const MacroStep& step : _listStep )
        {
            builder.clear();
            builder.appendFormat( "|step=%#:%#,delay=%#,minhp=%#,maxhp=%#", getEnumName( step._action._kind ), step._action._id.c_str(), step._delay.toSecondsFloat32(),
                                  step._minHealthRatio, step._maxHealthRatio );
            if ( step._attribute.empty() == false )
                builder.appendFormat( ",res=%#:%#", step._attribute.c_str(), step._minAttribute );
            if ( step._bNeedsTarget )
                builder.append( ",target" );
            text.append( builder.view() );
        }
        return text;
    }

    optional<SkillMacro> SkillMacro::fromText( string_view text )
    {
        SkillMacro macro;
        bool       bValid = true;
        StringUtil::forEachToken( text, "|", [&]( string_view token )
        {
            string_view key;
            string_view value;
            if ( StringUtil::trySplitOnce( token, '=', key, value ) == false )
            {
                bValid = false;
                return;
            }
            if ( key == "name" )
            {
                macro._name = hashed_string( value );
            }
            else if ( key == "mode" )
            {
                const optional<MacroRunMode> mode = tryParseEnum<MacroRunMode>( value );
                bValid                            = bValid && mode.has_value();
                if ( mode.has_value() )
                    macro._mode = *mode;
            }
            else if ( key == "repeat" )
            {
                const bool bRead = StringUtil::parseInt( value, macro._repeat );
                bValid           = bValid && bRead && macro._repeat >= 0;
            }
            else if ( key == "stop" )
            {
                const bool bRead = StringUtil::parseFloat( value, macro._stopHealthRatio );
                bValid           = bValid && bRead;
            }
            else if ( key == "step" )
            {
                const optional<MacroStep> step = SkillMacroInternal::parseStep( value );
                bValid                         = bValid && step.has_value();
                if ( step.has_value() )
                    macro._listStep.push_back( *step );
            }
            else
            {
                bValid = false;
            }
        } );
        const bool bEmpty = macro._name.empty() || macro._listStep.empty();
        if ( bValid == false || bEmpty )
            return nullopt;
        return macro;
    }

    void SkillMacroRunner::start( const hashed_string& name )
    {
        if ( name != _paused )
        {
            _step      = 0;
            _doneCount = 0;
        }
        _paused  = hashed_string{};
        _running = name;
        _wait.clear();
    }

    void SkillMacroRunner::stop()
    {
        _running   = hashed_string{};
        _paused    = hashed_string{};
        _step      = 0;
        _doneCount = 0;
        _wait.clear();
    }

    void SkillMacroRunner::advance( GameSeconds deltaTime, const SkillMacro& macro, const MacroPolicy& policy, IMacroActionSink& sink )
    {
        if ( isRunning() == false )
            return;
        const int32 count = static_cast<int32>( macro._listStep.size() );
        if ( policy._bAllowed == false || count == 0 )
        {
            stop();
            return;
        }
        // 쓰러지면 매크로의 중단 조건과 무관하게 끝난다.
        const optional<float32> health = sink.getHealthRatio();
        const bool              bDown  = health.has_value() && *health <= 0.0f;
        const bool              bLow   = health.has_value() && *health < macro._stopHealthRatio;
        if ( bDown || bLow )
        {
            stop();
            return;
        }
        if ( _wait.isActive() )
        {
            (void)_wait.update( deltaTime );
            if ( _wait.isActive() )
                return;
        }
        if ( macro._mode == MacroRunMode::Priority )
        {
            for ( const MacroStep& step : macro._listStep )
            {
                if ( tryStep( step, policy, sink ) )
                {
                    ++_doneCount;
                    completeStep( macro, policy );
                    return;
                }
            }
            return;
        }
        for ( int32 scanned = 0; scanned < count; ++scanned )
        {
            if ( _step >= count )
                _step = 0;
            const bool bActed = tryStep( macro._listStep[static_cast<size_t>( _step )], policy, sink );
            ++_step;
            const bool bLapEnded = _step >= count;
            if ( bLapEnded )
            {
                _step = 0;
                ++_doneCount;
            }
            if ( bActed )
            {
                completeStep( macro, policy );
                return;
            }
            const bool bFinished = bLapEnded && macro._repeat > 0 && _doneCount >= macro._repeat;
            if ( bFinished )
            {
                stop();
                return;
            }
        }
    }

    bool SkillMacroRunner::tryStep( const MacroStep& step, const MacroPolicy& policy, IMacroActionSink& sink )
    {
        const bool bReady = step.isMet( sink ) && sink.canPerform( step._action );
        if ( bReady == false || sink.perform( step._action ) == false )
            return false;
        _wait.start( step._delay < policy._minDelay ? policy._minDelay : step._delay );
        ++_actionCount;
        return true;
    }

    void SkillMacroRunner::completeStep( const SkillMacro& macro, const MacroPolicy& policy )
    {
        const bool bFinished = macro._repeat > 0 && _doneCount >= macro._repeat;
        if ( bFinished )
        {
            stop();
        }
        else if ( policy._bOneActionPerPress )
        {
            _paused  = _running;
            _running = hashed_string{};
        }
    }
} // namespace sw
