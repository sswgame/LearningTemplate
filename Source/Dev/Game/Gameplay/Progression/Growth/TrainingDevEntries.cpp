#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/EvolutionDef.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/TrainingComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kTrainingField{};
        template <>
        constexpr PrivateField<&TrainingComponent::_completedCount> kTrainingField<struct CompletedCount>{};
        template <>
        constexpr PrivateField<&TrainingComponent::_sparHits> kTrainingField<struct SparHits>{};
    } // namespace

    /**
     * @struct TrainingDevEntries
     * @brief `TrainingComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct TrainingDevEntries final : DevEntryExtension<TrainingDevEntries, TrainingComponent>
    {
        REFLECT_BODY();

        /** @brief 개발 명령 `train.away <object> <seconds>` — 게임을 끈 시간을 흉내 냅니다. */
        FUNCTION( DevCommand = "train.away", Tooltip = "Advance training as if the game had been closed for the given seconds" )
        bool simulateAway( float32 seconds )
        {
            if ( seconds <= 0.0f )
                return false;
            ReflectedMethod<void( Duration )>::call( getTarget(), "advanceOffline", Duration::fromSeconds( seconds ) );
            return true;
        }
        /** @brief 개발 명령 `train.start <object> <drill>` — 시작했으면 true. */
        FUNCTION( DevCommand = "train.start", Tooltip = "Start a training drill" )
        bool startByName( const hashed_string& drillID ) { return getTarget().start( drillID ) == TrainingResult::Started; }
        FUNCTION( Watch = "Training.Completed", Tooltip = "Drills finished, including failed trials" )
        int32 getCompletedCount() const { return kTrainingField<CompletedCount>.read( getTarget() ); }
        FUNCTION( Watch = "Training.Passed", Tooltip = "Whether the last finished drill was rewarded" )
        bool isLastPassed() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bLastPassed" ); }
        FUNCTION( Watch = "Training.HitsTaken", Tooltip = "Sparring hits taken during the current or last drill" )
        int32 getSparHits() const { return kTrainingField<SparHits>.read( getTarget() ); }
    };
} // namespace sw

#include "TrainingDevEntries.cpp.gen.inl"
