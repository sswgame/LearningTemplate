#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Input/Map/GameInputView.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewBatch.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Client/CardBattleHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardBattleGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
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
        static constexpr float32 kPickThreshold = 0.5f;  ///< 축이 이보다 기울어야 한 장 옮긴다(스틱 떨림을 고르기로 읽지 않게)
        static constexpr float32 kCardWidth     = 1.0f;  ///< 카드 폭(m)
        static constexpr float32 kCardLength    = 1.5f;  ///< 카드 길이(m)
        static constexpr float32 kCardThickness = 0.05f; ///< 카드 두께(m)
        static constexpr float32 kCardSpacing   = 1.2f;  ///< 손패 사이 간격(m)
        static constexpr float32 kPickedLift    = 0.4f;  ///< 고른 카드를 들어 올리는 높이(m)
        static constexpr float32 kPileX         = -5.0f; ///< 뽑을 더미 자리(m)
        static constexpr float32 kDiscardX      = 5.0f;  ///< 버린 더미 자리(m)
        static constexpr float32 kEnemyZ        = 5.0f;  ///< 상대 자리(m)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        CardBattleViewComponent();
        ~CardBattleViewComponent() override;

        void onBeginPlay() override;

    protected:
        /** @brief 플레이가 끝날 때 세운 모습을 지우고 HUD 에서 뷰모델을 뗍니다. */
        void destroyViews( GameObjectManager& manager ) override;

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

    CardBattleViewComponent::CardBattleViewComponent()
        : GameModeViewComponent( GameModeViewBinding::of<&CardBattleViewComponent::updateView, &CardBattleViewComponent::submitInput>() )
        , _cardViews{}
        , _enemyViews{}
        , _hudViewModel{ nullptr }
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

    void CardBattleViewComponent::destroyViews( GameObjectManager& manager )
    {
        _cardViews.destroyAll( manager );
        _enemyViews.destroyAll( manager );
        _hudViewModel.reset(); // 지워지는 뷰모델은 HUD 가 스스로 뗀다
    }

    void CardBattleViewComponent::updateView( GameObjectManager& manager, CardBattleGameModeComponent& director )
    {
        dispatchInput( manager, director );
        _selectedCard = MathUtil::clamp( _selectedCard, 0, MathUtil::max( 0, director.getHandCount() - 1 ) ); // 낸 카드만큼 손이 줄었다
        showBattle( manager, director );
        updateHUD( director );
    }

    void CardBattleViewComponent::submitInput( const GameModeInput& input, CardBattleGameModeComponent& director )
    {
        const int32 fresh = _pickEdge.consume( input.getVector2D( _moveAction )._x, kPickThreshold );
        _selectedCard     = MathUtil::clamp( _selectedCard + fresh, 0, MathUtil::max( 0, director.getHandCount() - 1 ) );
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
        const float32     firstX = -0.5f * kCardSpacing * static_cast<float32>( count - 1 );
        const float3      cardScale{ kCardWidth, kCardThickness, kCardLength };
        _cardViews.begin();
        for ( int32 handIndex = 0; handIndex < count; ++handIndex )
        {
            const bool       bPicked = handIndex == _selectedCard;
            const SRGBColor& color   = bPicked ? _pickedColor : director.isPlayable( handIndex ) ? _playableColor
                                                                                                 : _disabledColor;
            (void)_cardViews.show( manager, _cardPrefab, AbsolutePosition{
                                                             float3{ firstX + kCardSpacing * static_cast<float32>( handIndex ), bPicked ? kPickedLift : 0.0f, 0.0f }
            },
                                   cardScale, 0.0f, color );
        }
        // 더미는 장수만큼 두꺼운 한 덩이로 보인다.
        const auto showPile = [&]( float32 x, const CardPile& pile )
        {
            if ( pile.isEmpty() )
                return;
            const float32 thickness = kCardThickness * static_cast<float32>( pile.getCount() );
            (void)_cardViews.show( manager, _cardPrefab, AbsolutePosition{
                                                             float3{ x, thickness * 0.5f, 0.0f }
            },
                                   float3{ kCardWidth, thickness, kCardLength }, 0.0f, _pileColor );
        };
        showPile( kPileX, battle.getDrawPile() );
        showPile( kDiscardX, battle.getDiscardPile() );
        _cardViews.end( manager );

        _enemyViews.begin();
        if ( battle.getPhase() != MatchResult::Win )
        {
            (void)_enemyViews.show( manager, _enemyPrefab, AbsolutePosition{
                                                               float3{ 0.0f, 0.0f, kEnemyZ }
            },
                                    float3{ 1.0f, 1.0f, 1.0f }, MathUtil::kPi, _enemyColor );
        }
        _enemyViews.end( manager );
    }

    void CardBattleViewComponent::updateHUD( const CardBattleGameModeComponent& director )
    {
        GameObject* const pOwner = getOwner();
        if ( pOwner == nullptr )
            return;
        (void)ensureHUDViewModel( _hudViewModel );
        const CardBattle&              battle  = director.getBattle();
        const CardBattleEffect* const  pIntent = director.findEnemyIntent();
        const CardBattleCardDef* const pPicked = _selectedCard < director.getHandCount() ? battle.findCardDef( battle.getHand().getAt( _selectedCard ) ) : nullptr;
        _hudViewModel->setPlayerHP( battle.getPlayerHP() );
        _hudViewModel->setPlayerBlock( battle.getPlayerBlock() );
        _hudViewModel->setEnemyHP( battle.getEnemy()._hp );
        _hudViewModel->setEnemyIntent( pIntent != nullptr ? pIntent->_amount : 0 );
        _hudViewModel->setEnergy( battle.getEnergy() );
        _hudViewModel->setTurn( battle.getTurn() );
        _hudViewModel->setCost( pPicked != nullptr ? pPicked->_cost : 0 );
        _hudViewModel->setDrawCount( battle.getDrawPile().getCount() );
        _hudViewModel->setResult( battle.getPhase() );
    }
} // namespace sw

#include "CardBattleViewComponent.cpp.gen.inl"
