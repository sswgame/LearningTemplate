#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Client/Progression/AchievementScreenComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct AchievementScreenDevEntries
     * @brief `AchievementScreenComponent` 의 감시 값 · 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct AchievementScreenDevEntries final : DevEntryExtension<AchievementScreenDevEntries, AchievementScreenComponent>
    {
        REFLECT_BODY();

        /** @brief 화면의 줄 @p row 를 누릅니다(시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool pickAchievementRow( int32 row ) { return RowPanelScreen::pressRow<&AchievementScreenComponent::populateRows>( getTarget(), row ); }
        FUNCTION( Watch = "AchievementScreen.Open", Tooltip = "Whether the achievement screen of the target is open" )
        bool isScreenOpen() const { return getTarget().hasOpenScreen(); }
    };
} // namespace sw

#include "AchievementScreenDevEntries.cpp.gen.inl"
