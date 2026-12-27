#include "pch.h"

#include "Game/Framework/Runtime/World/Encounter/StepEncounterCounter.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    void StepEncounterCounter::advance()
    {
        ++_totalSteps;
        if ( _stepsSinceEncounter < kNoEncounterYet )
            ++_stepsSinceEncounter;
    }

    bool StepEncounterCounter::roll( const StepEncounterRule& rule, DeterministicRandom32* pRandom ) const
    {
        if ( _stepsSinceEncounter <= rule._graceSteps )
            return false;
        switch ( rule._mode )
        {
            case StepEncounterMode::Period:
            {
                return isPeriodicEncounter( rule._rate, static_cast<uint32>( _totalSteps ) );
            }
            case StepEncounterMode::Chance:
            {
                SW_ASSERT( pRandom != nullptr );
                // 걸음마다 난수를 하나 쓴다(유예 중에는 쓰지 않는다). 끄는 값(0 이하)도 난수를 쓴다 — 예전 JRPG 판정과 같은 바이트를 낸다.
                return pRandom != nullptr && pRandom->nextChance( rule._rate );
            }
            case StepEncounterMode::Range:
            {
                if ( rule._maxSteps <= 0 )
                    return false;
                // 조우한 적이 없으면 첫 걸음부터 센다. 지난 조우가 난 걸음이 뽑기의 소금이라 다음 조우까지 같은 수가 나오고, 저장한 셈 둘만으로 이어진다.
                const int32  sinceSteps = MathUtil::min( _stepsSinceEncounter, _totalSteps );
                const uint32 salt       = static_cast<uint32>( _totalSteps - sinceSteps );
                return sinceSteps >= DeterministicRandom32::mapToRange( DeterministicRandom32::deriveSeed( rule._seed, salt ), rule._minSteps, rule._maxSteps );
            }
        }
        return false;
    }

    void StepEncounterCounter::reset()
    {
        _stepsSinceEncounter = kNoEncounterYet;
        _totalSteps          = 0;
    }

    bool StepEncounterCounter::restore( int32 stepsSinceEncounter, int32 totalSteps )
    {
        const bool bValid = 0 <= stepsSinceEncounter && stepsSinceEncounter <= kNoEncounterYet && 0 <= totalSteps;
        if ( bValid == false )
            return false;
        _stepsSinceEncounter = stepsSinceEncounter;
        _totalSteps          = totalSteps;
        return true;
    }

    bool StepEncounterCounter::isPeriodicEncounter( float32 rate, uint32 stepCount )
    {
        // 0이면 조우가 나지 않는다. 야생 조우를 끄려고 rate 0 을 넣는 경우가 이에 해당한다. NaN 은 아래 두 비교를 모두 지나 정수 변환까지 간다.
        if ( MathUtil::isFinite( rate ) == false || rate <= 0.0f )
            return false;
        // 1 이상이면 매 걸음 조우한다. 1/rate 를 uint32 로 자르면 그 구간이 통째로 0이 되어
        // "주기 0" 이 된다. 이것을 다른 주기로 바꾸면 높은 확률이 낮은 빈도가 되어 버린다.
        if ( rate >= 1.0f )
            return true;

        // 아주 작은 rate 는 1/rate 가 uint32 밖이라 변환이 정의되지 않은 동작이다 — uint32 최댓값(사실상 조우 없음)으로 묶는다
        // 나누기는 float 로 둔다(0.1f 는 float 에서 10 이지만 double 에서는 9.99… 라 주기가 바뀐다).
        const uint32 period = static_cast<uint32>( MathUtil::min<float64>( 1.0f / rate, MathUtil::kMaxUInt32 ) );
        return period <= 1u || ( stepCount % period ) == 0u;
    }
} // namespace sw
