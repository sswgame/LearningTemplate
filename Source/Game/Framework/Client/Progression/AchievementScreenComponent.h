/**
 * @file AchievementScreenComponent.h
 * @brief 업적 목록 · 진행 화면을 여는 클라이언트 컴포넌트입니다. 버튼 이름을 적으면 폰의 그 버튼으로, 개발 명령으로도 엽니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AchievementScreenComponent
     * @brief 업적마다 그림 · 이름 · 진행률 · 설명 줄을 보이고, 풀렸는데 안 받은 보상에는 받기 줄을 붙입니다. 받기는 같은 오브젝트의 `AchievementRewardComponent` 가 합니다.
     */
    REFLECT( Category = "UI", DisplayName = "Achievement Screen", Tooltip = "Opens the achievement list of the player" )
    class SW_GAME_API AchievementScreenComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( AchievementScreenComponent );

        static constexpr float64 kPercentScale = 100.0;

        explicit AchievementScreenComponent( GameObject& owner );
        ~AchievementScreenComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 업적 화면을 엽니다. 이미 열렸거나 통계가 없는 게임이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool openAchievements();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool pickAchievementRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. 첫 줄은 푼 수입니다. */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "AchievementScreen.Open", Tooltip = "Whether the achievement screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // @p id 는 업적 id 다. 규칙이 거절하면 false 다.
        FUNCTION( Category = "Achievement Row", Tooltip = "Claim the reward of the achievement id" )
        bool claimReward( const hashed_string& id, int32 argument );

    private:
        void handleRow( int32 row );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Input", DisplayName = "Open Button", Tooltip = "Pawn button that opens the screen (empty: none)" )
        hashed_string _openButton{};
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        PROPERTY( Transient )
        optional<int32> _openIndex;
    };
} // namespace sw
