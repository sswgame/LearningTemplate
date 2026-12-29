#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardBattleGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardRunGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        /**
         * @struct CardRow
         * @brief 카드 한 줄의 고르기와 모습입니다. 전투의 손패와 갈림길 판의 자리가 함께 씁니다.
         * @details 카드 크기 · 들림 · 고르는 문턱 · 상대 자리가 두 뷰에서 같다. 줄 사이 간격만 뷰마다 다르다.
         */
        struct CardRow
        {
            static constexpr float32 kPickThreshold = 0.5f;  ///< 축이 이보다 기울어야 한 장 옮긴다(스틱 떨림을 고르기로 읽지 않게)
            static constexpr float32 kCardWidth     = 1.0f;  ///< 카드 폭(m)
            static constexpr float32 kCardLength    = 1.5f;  ///< 카드 길이(m)
            static constexpr float32 kCardThickness = 0.05f; ///< 카드 두께(m)
            static constexpr float32 kPickedLift    = 0.4f;  ///< 고른 카드를 들어 올리는 높이(m)
            static constexpr float32 kEnemyZ        = 5.0f;  ///< 상대 자리(m)

            /** @brief 고른 자리를 @p count 장 안으로 되돌립니다. 한 장도 없으면 0 입니다. */
            static int32 clampPick( int32 picked, int32 count ) { return MathUtil::clamp( picked, 0, MathUtil::max( 0, count - 1 ) ); }
            /** @brief 좌우 축 @p axis 를 한 번 기울일 때마다 고른 자리를 한 장 옮깁니다. */
            static int32 movePick( AxisStepEdge& edge, float32 axis, int32 picked, int32 count ) { return clampPick( picked + edge.consume( axis, kPickThreshold ), count ); }

            /** @brief 가운데 맞춘 @p count 장 가운데 @p index 번째 카드를 보입니다. */
            static void showCard( PrefabViewPool& views, GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, int32 index, int32 count, float32 spacing, bool bPicked, const SRGBColor& color )
            {
                const float32 firstX = -0.5f * spacing * static_cast<float32>( count - 1 );
                const float3  position{ firstX + spacing * static_cast<float32>( index ), bPicked ? kPickedLift : 0.0f, 0.0f };
                (void)views.show( manager, prefab, AbsolutePosition{ position }, float3{ kCardWidth, kCardThickness, kCardLength }, 0.0f, color );
            }

            /** @brief 줄 맞은편에 이쪽을 보는 상대를 보입니다. */
            static void showEnemy( PrefabViewPool& views, GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const SRGBColor& color )
            {
                const float3 position{ 0.0f, 0.0f, kEnemyZ };
                (void)views.show( manager, prefab, AbsolutePosition{ position }, float3{ 1.0f, 1.0f, 1.0f }, MathUtil::kPi, color );
            }
        };
    } // namespace

    /**
     * @class CardBattleHUDViewModel
     * @brief 덱 전투 HUD 의 뷰모델입니다. `CardBattleViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "CardGame HUD View Model" )
    class CardBattleHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Player HP" )
        int32 _playerHP{ 0 }; ///< 내 체력입니다
        PROPERTY( DisplayName = "Player Block" )
        int32 _playerBlock{ 0 }; ///< 내 방어입니다
        PROPERTY( DisplayName = "Enemy HP" )
        int32 _enemyHP{ 0 }; ///< 적 체력입니다
        PROPERTY( DisplayName = "Enemy Intent" )
        int32 _enemyIntent{ 0 }; ///< 적이 이번 턴에 할 일의 양입니다
        PROPERTY( DisplayName = "Energy" )
        int32 _energy{ 0 }; ///< 남은 에너지입니다
        PROPERTY( DisplayName = "Turn" )
        int32 _turn{ 0 }; ///< 턴입니다
        PROPERTY( DisplayName = "Cost" )
        int32 _cost{ 0 }; ///< 고른 카드의 비용입니다
        PROPERTY( DisplayName = "Draw Count" )
        int32 _drawCount{ 0 }; ///< 뽑을 더미 장수입니다
    };

    /**
     * @class CardBattleViewComponent
     * @brief 카드 게임 키트의 클라이언트 쪽입니다. `Move` 축을 좌우로 한 번 기울일 때 고른 카드가 한 장 옮겨 가고, 확정 액션은 카드 내기, 턴 끝 액션은 턴 끝으로 디렉터(`CardBattleGameModeComponent`)에 넘깁니다.
     * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_CardGame`, 전용 서버는 짓지 않는다). 디렉터의 명령(`playCard` · `endTurn`)과 읽기 API(`getBattle` 등)만 쓰고 전투(규칙)를 직접 고치지 않는다.
     *          고른 자리는 화면 하나의 상태라 판 상태에 싣지 않는다. 명령 · 모습은 틱 뒤 게임 스레드에서 낸다. 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둔다.
     */
    REFLECT( Category = "CardGame", DisplayName = "Card Battle View", Tooltip = "Client side of a deck battle: picks hand cards from input, shows the hand and the enemy and fills the HUD" )
    class CardBattleViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kCardSpacing = 1.2f;  ///< 손패 사이 간격(m)
        static constexpr float32 kPileX       = -5.0f; ///< 뽑을 더미 자리(m)
        static constexpr float32 kDiscardX    = 5.0f;  ///< 버린 더미 자리(m)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit CardBattleViewComponent( GameObject& owner );
        ~CardBattleViewComponent() override;

        void onBeginPlay() override;

    private:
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

        PROPERTY( NoSave )
        PrefabViewPool _cardViews;
        PROPERTY( NoSave )
        PrefabViewPool _enemyViews;
        PROPERTY( NoSave, ReadOnly, Watch = "CardBattle.SelectedCard", Tooltip = "Picked hand slot (0 = leftmost)" )
        int32 _selectedCard{ 0 }; ///< 고른 손패 자리
        PROPERTY( NoSave )
        AxisStepEdge _pickEdge; ///< 놓아야 다음 장으로 옮긴다
    };

    CardBattleViewComponent::CardBattleViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&CardBattleViewComponent::updateView, &CardBattleViewComponent::submitInput>() )
        , _cardViews{ *this }
        , _enemyViews{ *this }
        , _pickEdge{}
    {
    }

    CardBattleViewComponent::~CardBattleViewComponent() = default;

    void CardBattleViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _selectedCard = 0;
        _pickEdge.reset();
    }

    void CardBattleViewComponent::updateView( GameObjectManager& manager, CardBattleGameModeComponent& director )
    {
        dispatchInput( manager, director );
        _selectedCard = CardRow::clampPick( _selectedCard, director.getHandCount() ); // 낸 카드만큼 손이 줄었다
        drawFrame( manager, &CardBattleViewComponent::showBattle, manager, director );
        updateHUD( director );
    }

    void CardBattleViewComponent::submitInput( const GameModeInput& input, CardBattleGameModeComponent& director )
    {
        _selectedCard = CardRow::movePick( _pickEdge, input.getVector2D( _moveAction )._x, _selectedCard, director.getHandCount() );
        // 낼 수 없는 카드는 디렉터가 거절한다 — 고른 자리는 결과로 바뀌지 않는다.
        if ( input.wasActionTriggered( _confirmAction ) )
            (void)director.playCard( _selectedCard );
        if ( input.wasActionTriggered( _endTurnAction ) )
            (void)director.endTurn(); // 카드를 내어 이겼으면 받지 않는다
    }

    void CardBattleViewComponent::showBattle( GameObjectManager& manager, const CardBattleGameModeComponent& director )
    {
        const CardBattle& battle = director.getBattle();
        const int32       count  = director.getHandCount();
        for ( int32 handIndex = 0; handIndex < count; ++handIndex )
        {
            const bool       bPicked = handIndex == _selectedCard;
            const SRGBColor& color   = bPicked ? _pickedColor : director.isPlayable( handIndex ) ? _playableColor
                                                                                                 : _disabledColor;
            CardRow::showCard( _cardViews, manager, _cardPrefab, handIndex, count, kCardSpacing, bPicked, color );
        }
        // 더미는 장수만큼 두꺼운 한 덩이로 보인다.
        const auto showPile = [&]( float32 x, const CardPile& pile )
        {
            if ( pile.isEmpty() )
                return;
            const float32 thickness = CardRow::kCardThickness * static_cast<float32>( pile.getCount() );
            (void)_cardViews.show( manager, _cardPrefab, AbsolutePosition{
                                                             float3{ x, thickness * 0.5f, 0.0f }
            },
                                   float3{ CardRow::kCardWidth, thickness, CardRow::kCardLength }, 0.0f, _pileColor );
        };
        showPile( kPileX, battle.getDrawPile() );
        showPile( kDiscardX, battle.getDiscardPile() );

        if ( battle.getPhase() != MatchResult::Win )
            CardRow::showEnemy( _enemyViews, manager, _enemyPrefab, _enemyColor );
    }

    void CardBattleViewComponent::updateHUD( const CardBattleGameModeComponent& director )
    {
        CardBattleHUDViewModel&        hud     = ensureHUDViewModel<CardBattleHUDViewModel>();
        const CardBattle&              battle  = director.getBattle();
        const CardBattleEffect* const  pIntent = director.findEnemyIntent();
        const CardBattleCardDef* const pPicked = _selectedCard < director.getHandCount() ? battle.findCardDef( battle.getHand().getAt( _selectedCard ) ) : nullptr;
        hud.set( hud._playerHP, battle.getPlayerHP() );
        hud.set( hud._playerBlock, battle.getPlayerBlock() );
        hud.set( hud._enemyHP, battle.getEnemy()._hp );
        hud.set( hud._enemyIntent, pIntent != nullptr ? pIntent->_amount : 0 );
        hud.set( hud._energy, battle.getEnergy() );
        hud.set( hud._turn, battle.getTurn() );
        hud.set( hud._cost, pPicked != nullptr ? pPicked->_cost : 0 );
        hud.set( hud._drawCount, battle.getDrawPile().getCount() );
    }

    /**
     * @class CardRunViewComponent
     * @brief 갈림길 판의 클라이언트 쪽입니다. 지금 단계의 고를 자리를 카드 한 줄로 보이고, `Move` 축으로 옮겨 확정 · 턴 끝(건너뛰기) · 제물 표시를 디렉터에 냅니다.
     * @details 단계별 규칙은 디렉터가 안다 — 뷰는 자리 수와 자리의 상태(켜짐 · 표시 · 지도 노드 종류)만 읽는다. 카드 줄(`CardRow`)을 전투 뷰와 같이 써 이 .cpp 에 둔다.
     */
    REFLECT( Category = "CardGame", DisplayName = "Card Run View", Tooltip = "Client side of a deck building run: shows the choices of the current step and sends picks to the director" )
    class CardRunViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kCardSpacing = 1.1f; ///< 자리 사이 간격(m)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit CardRunViewComponent( GameObject& owner );
        ~CardRunViewComponent() override;

        void onBeginPlay() override;

    private:
        void updateView( GameObjectManager& manager, CardRunGameModeComponent& director );
        void submitInput( const GameModeInput& input, CardRunGameModeComponent& director );
        void showStep( GameObjectManager& manager, const CardRunGameModeComponent& director );
        void updateHUD( const CardRunGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action: left/right steps the picked slot (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Confirm Action" )
        hashed_string _confirmAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Skip Action", Tooltip = "Ends the turn or skips the choice" )
        hashed_string _skipAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Tribute Action", Tooltip = "Marks the picked hand card as a tribute" )
        hashed_string _tributeAction{};
        PROPERTY( Category = "View", DisplayName = "Card Prefab", Required )
        AssetRef<PrefabAsset> _cardPrefab;
        PROPERTY( Category = "View", DisplayName = "Enemy Prefab", Required )
        AssetRef<PrefabAsset> _enemyPrefab;
        PROPERTY( Required, Category = "View", DisplayName = "Enabled Color" )
        SRGBColor _enabledColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Disabled Color" )
        SRGBColor _disabledColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Picked Color" )
        SRGBColor _pickedColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Marked Color" )
        SRGBColor _markedColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Rest Node Color" )
        SRGBColor _restColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Altar Node Color" )
        SRGBColor _altarColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Enemy Color" )
        SRGBColor _enemyColor{};

        PROPERTY( NoSave )
        PrefabViewPool _cardViews;
        PROPERTY( NoSave )
        PrefabViewPool _enemyViews;
        PROPERTY( NoSave, ReadOnly, Watch = "CardRun.SelectedSlot", Tooltip = "Picked slot (0 = leftmost)" )
        int32 _selectedSlot{ 0 };
        PROPERTY( NoSave )
        AxisStepEdge _pickEdge;
    };

    CardRunViewComponent::CardRunViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&CardRunViewComponent::updateView, &CardRunViewComponent::submitInput>() )
        , _cardViews{ *this }
        , _enemyViews{ *this }
        , _pickEdge{}
    {
    }

    CardRunViewComponent::~CardRunViewComponent() = default;

    void CardRunViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _selectedSlot = 0;
        _pickEdge.reset();
    }

    void CardRunViewComponent::updateView( GameObjectManager& manager, CardRunGameModeComponent& director )
    {
        dispatchInput( manager, director );
        _selectedSlot = CardRow::clampPick( _selectedSlot, director.getSlotCount() );
        drawFrame( manager, &CardRunViewComponent::showStep, manager, director );
        updateHUD( director );
    }

    void CardRunViewComponent::updateHUD( const CardRunGameModeComponent& director )
    {
        RunHUDViewModel& hud = ensureHUDViewModel<RunHUDViewModel>();
        vector<string>   listStatus; // 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다
        if ( director.hasRun() )
        {
            listStatus.push_back( SW_LOCALIZED_MESSAGE( "CardRun", "Status" ).addInteger( "health", director.findPlayerHP().value_or( 0 ) ).addInteger( "deck", director.getRun().getDeckSize() ).str() );
            if ( director.findBattle() != nullptr )
                listStatus.push_back( SW_LOCALIZED_MESSAGE( "CardRun", "Enemy" ).addInteger( "health", director.findEnemyHP().value_or( 0 ) ).str() );
            if ( director.getRun().getFloor() == RunMap::kStart ) // 길에 오르기 전에는 여정을 바꿀 수 있다
                listStatus.push_back( SW_LOCALIZED_MESSAGE( "CardRun", "Run" ).addText( "run", director.getRun().getRunID().c_str() ).str() );
        }
        hud.setLines( LocalizedMessage::join( "  ", listStatus ), director.findSlotLabel( _selectedSlot ), string{} );
    }

    void CardRunViewComponent::submitInput( const GameModeInput& input, CardRunGameModeComponent& director )
    {
        _selectedSlot = CardRow::movePick( _pickEdge, input.getVector2D( _moveAction )._x, _selectedSlot, director.getSlotCount() );
        if ( input.wasActionTriggered( _tributeAction ) )
        {
            // 지도에서는 같은 키가 자리에서 일어난다
            if ( director.findStep() == CardRunPhase::Map )
                (void)director.standUp();
            else
                (void)director.toggleTribute( _selectedSlot );
        }
        if ( input.wasActionTriggered( _confirmAction ) )
            (void)director.confirm( _selectedSlot );
        if ( input.wasActionTriggered( _skipAction ) )
            (void)director.skip();
    }

    void CardRunViewComponent::showStep( GameObjectManager& manager, const CardRunGameModeComponent& director )
    {
        const int32 count = director.getSlotCount();
        for ( int32 slot = 0; slot < count; ++slot )
        {
            const bool                   bPicked = slot == _selectedSlot;
            const optional<CardRunPhase> phase   = director.findSlotPhase( slot );
            SRGBColor                    color   = director.isSlotEnabled( slot ) ? _enabledColor : _disabledColor;
            if ( phase == CardRunPhase::Rest )
                color = _restColor;
            else if ( phase == CardRunPhase::Altar )
                color = _altarColor;
            if ( director.isSlotMarked( slot ) )
                color = _markedColor;
            if ( bPicked )
                color = _pickedColor;
            CardRow::showCard( _cardViews, manager, _cardPrefab, slot, count, kCardSpacing, bPicked, color );
        }
        if ( director.findBattle() != nullptr )
            CardRow::showEnemy( _enemyViews, manager, _enemyPrefab, _enemyColor );
    }
} // namespace sw

#include "CardBattleViewComponent.cpp.gen.inl"
