#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/SquadTrial.h"

#include "Core/Math/MathUtil.h"
#include "Core/Time/Duration.h"

namespace sw
{
    namespace
    {
        struct SquadTrialInternal
        {
            static constexpr int32 kButtonBits = 8; ///< 묶은 정수에서 버튼이 드는 아래 비트 수
            static constexpr int32 kButtonEnd  = 1 << static_cast<int32>( SquadButton::Count );
            static_assert( static_cast<int32>( SquadButton::Count ) <= kButtonBits );
        };
    } // namespace

    int32 SquadInputRun::pack() const
    {
        return ( _stepCount << SquadTrialInternal::kButtonBits ) | static_cast<int32>( _buttonMask );
    }

    optional<SquadInputRun> SquadInputRun::unpack( int32 packed )
    {
        using Internal          = SquadTrialInternal;
        const int32 stepCount   = packed >> Internal::kButtonBits;
        const int32 buttonMask  = packed & ( ( 1 << Internal::kButtonBits ) - 1 );
        const bool  bStepsFit   = 1 <= stepCount && stepCount <= kMaxStepCount;
        const bool  bButtonsFit = buttonMask < Internal::kButtonEnd;
        if ( bStepsFit == false || bButtonsFit == false )
            return nullopt;
        return SquadInputRun{ static_cast<uint32>( buttonMask ), stepCount };
    }

    void SquadInputRecorder::push( uint32 buttonMask )
    {
        if ( _current._buttonMask != buttonMask || _current._stepCount >= SquadInputRun::kMaxStepCount )
            flush();
        _current._buttonMask = buttonMask;
        ++_current._stepCount;
    }

    void SquadInputRecorder::flush()
    {
        if ( _current._stepCount > 0 )
            _listRun.push_back( _current );
        _current = SquadInputRun{};
    }

    void SquadInputRecorder::clear()
    {
        _listRun.clear();
        _current = SquadInputRun{};
    }

    vector<SquadInputRun> SquadInputRecorder::takeRuns()
    {
        vector<SquadInputRun> listRun = std::move( _listRun );
        _listRun.clear();
        return listRun;
    }

    bool SquadTrial::start( const SquadBattleDef& setup, const WeaponCatalog& weapons, const ProjectileCatalog& projectiles, const SquadBattle::Modifiers& modifiers, uint32 seed, Duration timeLimit )
    {
        const bool bStarted = _battle.start( setup, weapons, projectiles, modifiers, seed );
        _stepCount          = 0;
        _stepLimit          = timeLimit > Duration::zero() ? MathUtil::max( 1, MathUtil::roundToInt<int32>( timeLimit.toSecondsFloat32() / kStepSeconds ) ) : 0;
        _bRunning           = bStarted ? SW_TRUE : SW_FALSE;
        return bStarted;
    }

    void SquadTrial::step( const SquadBattleDef& setup, const ElementChart* pChart, uint32 buttonMask )
    {
        if ( isRunning() == false )
            return;
        const auto isOn = [buttonMask]( SquadButton button )
        { return ( buttonMask & SquadInputRun::makeMask( button ) ) != 0; };
        if ( isOn( SquadButton::Switch ) )
            _battle.switchControlled();
        if ( isOn( SquadButton::AimMode ) )
            _battle.toggleAimMode();
        if ( isOn( SquadButton::AimNext ) )
            _battle.cycleAim( setup );
        if ( isOn( SquadButton::Burst ) )
            (void)_battle.burst( setup ); // 맡은 분대원이 없으면 아무 일도 없다
        if ( isOn( SquadButton::Reload ) )
            _battle.reload();
        _battle.update( setup, pChart, isOn( SquadButton::Fire ), GameSeconds{ kStepSeconds } );
        ++_stepCount;
        const bool bTimeOver = _stepLimit > 0 && _stepCount >= _stepLimit;
        if ( _battle.getResult() != MatchResult::Ongoing || bTimeOver )
            _bRunning = SW_FALSE;
    }
} // namespace sw
