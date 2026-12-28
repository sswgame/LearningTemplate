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

        explicit TrainingPanelComponent( GameObject& owner );
        ~TrainingPanelComponent() override;

        void onEndPlay() override;

        /** @brief 수련 화면을 엽니다. 이미 열렸거나 수련 컴포넌트가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", Exec )
        bool openTraining();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", Exec )
        bool pickTrainingRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. */
        void populateRows( vector<PanelRow>& outRows );

        FUNCTION( Watch = "Training.Open", Tooltip = "Whether the training screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // @p id 는 훈련 id 다. 규칙이 거절하면 false 다.
        FUNCTION( Category = "Training Row", Tooltip = "Start the drill id" )
        bool startDrill( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Training Row", Tooltip = "Turn the idle repeat of drills on or off" )
        bool toggleRepeat( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Training Row", Tooltip = "Cancel the running drill" )
        bool cancelDrill( const hashed_string& id, int32 argument );

    private:
        void handleRow( int32 row );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Transient )
        UIOwnedScreen _screen;
    };
} // namespace sw
