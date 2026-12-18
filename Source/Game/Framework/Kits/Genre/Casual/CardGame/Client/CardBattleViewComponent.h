/**
 * @file CardBattleViewComponent.h
 * @brief 카드 게임 키트의 클라이언트 쪽 — 입력 맵 액션으로 손패를 골라 디렉터(`CardBattleGameModeComponent`)에 카드 내기 · 턴 끝 명령을 내고, 손패 · 상대를 프리팹으로 보이며 HUD 뷰모델을 채웁니다.
 * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_CardGame`, 전용 서버는 짓지 않는다). 디렉터의 명령(`playCard` · `endTurn`)과 읽기 API(`getBattle` 등)만 쓰고 전투(규칙)를 직접 고치지 않는다.
 *          고른 자리는 화면 하나의 상태라 판 상태에 싣지 않는다. 디렉터는 같은 오브젝트에 먼저 붙인다 — 등록(`onRegister`)에서 찾아 핸들로 든다. 명령 · 모습은 틱 뒤 게임 스레드에서 낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Input/Map/GameInputView.h"
#include "Engine/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewBatch.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CardBattleGameModeComponent;
    class CardBattleHUDViewModel;
    class GameObjectManager;

    /**
     * @class CardBattleViewComponent
     * @brief `Move` 축을 좌우로 한 번 기울일 때 고른 카드가 한 장 옮겨 가고, 확정 액션은 카드 내기, 턴 끝 액션은 턴 끝으로 디렉터에 넘깁니다.
     */
    REFLECT( Category = "CardGame", DisplayName = "Card Battle View", Tooltip = "Client side of a deck battle: picks hand cards from input, shows the hand and the enemy and fills the HUD" )
    class SW_KIT_CLIENT_API CardBattleViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        CardBattleViewComponent();
        ~CardBattleViewComponent() override;

        void onBeginPlay() override;

    private:
        /** @brief 플레이가 끝날 때 세운 모습을 지우고 HUD 에서 뷰모델을 뗍니다. */
        void destroyViews( GameObjectManager& manager ) override;
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 내고 모습과 HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, CardBattleGameModeComponent& director );
        /** @brief 고르기를 옮기고 확정 · 턴 끝을 디렉터에 냅니다. */
        void submitInput( const GameModeInput& input, CardBattleGameModeComponent& director );
        /** @brief 손패 · 더미 · 상대를 보입니다. */
        void showBattle( GameObjectManager& manager, const CardBattleGameModeComponent& director );
        /** @brief HUD 뷰모델을 채웁니다. HUD 가 없는 씬이면 값만 듭니다. */
        void updateHUD( const CardBattleGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action: left/right steps the picked card (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Confirm Action", Tooltip = "InputMap action that plays the picked card (required)" )
        hashed_string _confirmAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "End Turn Action", Tooltip = "InputMap action that ends the turn (required)" )
        hashed_string _endTurnAction{};
        PROPERTY( Category = "View", DisplayName = "Card Prefab", Required, Tooltip = "Unit piece stretched to a card" )
        AssetRef<PrefabAsset> _cardPrefab;
        PROPERTY( Category = "View", DisplayName = "Enemy Prefab", Required )
        AssetRef<PrefabAsset> _enemyPrefab;
        PROPERTY( Required, Category = "View", DisplayName = "Playable Color" )
        SRGBColor _playableColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Disabled Color" )
        SRGBColor _disabledColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Picked Color" )
        SRGBColor _pickedColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Pile Color" )
        SRGBColor _pileColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Enemy Color" )
        SRGBColor _enemyColor{};

        PROPERTY( Transient )
        PrefabViewBatch _cardViews;
        PROPERTY( Transient )
        PrefabViewBatch _enemyViews;
        PROPERTY( Transient )
        unique_ptr<CardBattleHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다)
        PROPERTY( Transient, ReadOnly, Watch = "CardBattle.SelectedCard", Tooltip = "Picked hand slot (0 = leftmost)" )
        int32 _selectedCard{ 0 }; ///< 고른 손패 자리
        PROPERTY( Transient )
        AxisStepEdge _pickEdge; ///< 놓아야 다음 장으로 옮긴다
    };
} // namespace sw
