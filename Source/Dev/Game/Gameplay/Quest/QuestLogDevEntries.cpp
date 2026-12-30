#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kQuestLogField{};
        template <>
        constexpr PrivateField<&QuestLogComponent::_questLog> kQuestLogField<struct QuestLogValue>{};
    } // namespace

    /**
     * @struct QuestLogDevEntries
     * @brief `QuestLogComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct QuestLogDevEntries final : DevEntryExtension<QuestLogDevEntries, QuestLogComponent>
    {
        REFLECT_BODY();

        /** @brief 퀘스트 @p questID 의 상태 이름(`QuestStatus`)입니다. 열리기 전이면 빈 글입니다. 플레이어가 둘이면 `Quest.Status` 는 이 기계의 일지만 읽으므로 오브젝트를 고르는 이 값을 쓴다. */
        FUNCTION( Watch = "QuestLog.Status", Tooltip = "Status of the quest (key) in the quest log on target" )
        string describeStatus( const hashed_string& questID ) const { return kQuestLogField<QuestLogValue>.read( getTarget() ).has_value() ? string( EnumNameCache::getEnumName( kQuestLogField<QuestLogValue>.read( getTarget() )->getStatus( questID ) ) ) : string{}; }
    };
} // namespace sw

#include "QuestLogDevEntries.cpp.gen.inl"
