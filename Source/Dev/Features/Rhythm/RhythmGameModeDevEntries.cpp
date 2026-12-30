#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/Component/RhythmGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kRhythmField{};
        template <>
        constexpr PrivateField<&RhythmGameModeComponent::_lastGrade> kRhythmField<struct LastGrade>{};
    } // namespace

    /**
     * @struct RhythmGameModeDevEntries
     * @brief `RhythmGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct RhythmGameModeDevEntries final : DevEntryExtension<RhythmGameModeDevEntries, RhythmGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Rhythm.LastGrade", Tooltip = "Grade of the last judgment (Miss for a missed one)" )
        hashed_string getLastGrade() const { return kRhythmField<LastGrade>.read( getTarget() ); }
        FUNCTION( Watch = "Rhythm.State", Tooltip = "MatchResult name of the song" )
        MatchResult getState() const { return getTarget().getSession().getState(); }
        FUNCTION( Watch = "Rhythm.Judged", Tooltip = "Judgments so far (long notes count twice)" )
        int32 getJudged() const { return getTarget().getSession().getJudgedCount(); }
        FUNCTION( Watch = "Rhythm.Missed", Tooltip = "Missed judgments" )
        int32 getMissed() const { return getTarget().getSession().getMissCount(); }
        FUNCTION( Watch = "Rhythm.MaxCombo", Tooltip = "Longest combo" )
        int32 getMaxCombo() const { return getTarget().getSession().getMaxCombo(); }
    };
} // namespace sw

#include "RhythmGameModeDevEntries.cpp.gen.inl"
