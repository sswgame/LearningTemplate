#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kDialogueRunnerField{};
        template <>
        constexpr PrivateField<&DialogueRunnerComponent::_choiceTimer> kDialogueRunnerField<struct ChoiceTimer>{};
    } // namespace

    /**
     * @struct DialogueRunnerDevEntries
     * @brief `DialogueRunnerComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct DialogueRunnerDevEntries final : DevEntryExtension<DialogueRunnerDevEntries, DialogueRunnerComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Dialogue.Marked", Tooltip = "Node id of the held testimony statement (0: none)" )
        uint32 getMarkedStatement() const { return getTarget().getRecord().getMarkedStatement(); }
        FUNCTION( Watch = "Dialogue.ChoiceRemaining", Tooltip = "Seconds left to answer the choice" )
        float32 getChoiceRemaining() const { return kDialogueRunnerField<ChoiceTimer>.read( getTarget() ).getRemaining(); }
        FUNCTION( Watch = "Dialogue.Backlog", Tooltip = "Number of lines in the dialogue log" )
        uint32 countBacklog() const { return static_cast<uint32>( getTarget().getRecord().getBacklog().size() ); }
        FUNCTION( Watch = "Dialogue.Checks", Tooltip = "Number of dice checks made" )
        uint32 countChecks() const { return static_cast<uint32>( getTarget().getRecord().getChecks().size() ); }
        FUNCTION( Watch = "Dialogue.Choices", Tooltip = "Number of choices made" )
        int32 countChoices() const { return getTarget().getRecord().computeStats()._choiceCount; }
        FUNCTION( Watch = "Dialogue.Remembered", Tooltip = "Number of choices the speaker remembers" )
        int32 countRemembered() const { return getTarget().getRecord().computeStats()._rememberedCount; }
        FUNCTION( Watch = "Dialogue.Silent", Tooltip = "Number of choices left unanswered" )
        int32 countSilent() const { return getTarget().getRecord().computeStats()._silentCount; }
        /** @brief 법정 기록에 든 증거의 설명 개정 번호입니다. 없으면 비어 있습니다. */
        FUNCTION( Watch = "Dialogue.Evidence", Tooltip = "Description revision of the court record entry given as key" )
        optional<int32> findEvidenceRevision( const hashed_string& evidenceID ) const { return getTarget().getRecord().getEvidence().findRevision( evidenceID ); }
    };
} // namespace sw

#include "DialogueRunnerDevEntries.cpp.gen.inl"
