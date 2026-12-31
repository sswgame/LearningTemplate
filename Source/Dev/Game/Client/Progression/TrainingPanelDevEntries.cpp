#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Client/Progression/TrainingPanelComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct TrainingPanelDevEntries
     * @brief `TrainingPanelComponent` 의 감시 값 · 명령입니다. 화면을 여는 함수는 그 형식의 공개 함수이고, 이름으로 부르는 것은 개발 도구뿐이다.
     */
    REFLECT()
    struct TrainingPanelDevEntries final : DevEntryExtension<TrainingPanelDevEntries, TrainingPanelComponent>
    {
        REFLECT_BODY();

        /** @brief 수련 화면을 엽니다. 이미 열렸거나 수련 컴포넌트가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool openTraining() { return getTarget().openTraining(); }
        /** @brief 화면의 줄 @p row 를 누릅니다(시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool pickTrainingRow( int32 row ) { return RowPanelScreen::pressRow<&TrainingPanelComponent::populateRows>( getTarget(), row ); }
        FUNCTION( Watch = "Training.Open", Tooltip = "Whether the training screen of the target is open" )
        bool isScreenOpen() const { return getTarget().hasOpenScreen(); }
    };
} // namespace sw

#include "TrainingPanelDevEntries.cpp.gen.inl"
