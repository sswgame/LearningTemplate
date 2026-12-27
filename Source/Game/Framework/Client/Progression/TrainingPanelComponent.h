/**
 * @file TrainingPanelComponent.h
 * @brief 조작 캐릭터의 수련 화면을 여는 클라이언트 컴포넌트입니다. 시작 · 비용 · 피로 · 시험 규칙은 같은 오브젝트의 `TrainingComponent` 가 판정합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class TrainingPanelComponent
     * @brief 머리 줄(승급 · 피로 · 진행) 아래에 과정마다 시작 줄과(시험 표적이 있으면) 측정 기록 줄, 반복 전환 줄, 그만두기 줄을 보입니다.
     *        시작할 수 없는 과정은 까닭(`TrainingResult`)을 적고 끕니다.
     */
    REFLECT( Category = "UI", DisplayName = "Training Panel", Tooltip = "Opens the training screen of the character on this object" )
    class SW_GAME_API TrainingPanelComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TrainingPanelComponent );

        static constexpr int32 kStart  = 1;
        static constexpr int32 kRepeat = 2;
        static constexpr int32 kCancel = 3;

        explicit TrainingPanelComponent( GameObject& owner );
        ~TrainingPanelComponent() override;

        void onEndPlay() override;

        /** @brief 수련 화면을 엽니다. 이미 열렸거나 수련 컴포넌트가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool openTraining();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool pickTrainingRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "Training.Open", Tooltip = "Whether the training screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

    private:
        void handleRow( int32 row );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Transient )
        UIOwnedScreen _screen;
    };
} // namespace sw
