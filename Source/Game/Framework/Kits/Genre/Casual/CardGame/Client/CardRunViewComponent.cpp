#include "pch.h"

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
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardRunGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CardRunViewComponent
     * @brief 갈림길 판의 클라이언트 쪽입니다. 지금 단계의 고를 자리를 카드 한 줄로 보이고, `Move` 축으로 옮겨 확정 · 턴 끝(건너뛰기) · 제물 표시를 디렉터에 냅니다.
     * @details 단계별 규칙은 디렉터가 안다 — 뷰는 자리 수와 자리의 상태(켜짐 · 표시 · 지도 노드 종류)만 읽는다. 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둔다.
     */
    REFLECT( Category = "CardGame", DisplayName = "Card Run View", Tooltip = "Client side of a deck building run: shows the choices of the current step and sends picks to the director" )
    class CardRunViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kPickThreshold = 0.5f;  ///< 축이 이보다 기울어야 한 자리 옮긴다
        static constexpr float32 kCardWidth     = 1.0f;  ///< 카드 폭(m)
        static constexpr float32 kCardLength    = 1.5f;  ///< 카드 길이(m)
        static constexpr float32 kCardThickness = 0.05f; ///< 카드 두께(m)
        static constexpr float32 kCardSpacing   = 1.1f;  ///< 자리 사이 간격(m)
        static constexpr float32 kPickedLift    = 0.4f;  ///< 고른 카드를 들어 올리는 높이(m)
        static constexpr float32 kEnemyZ        = 5.0f;  ///< 상대 자리(m)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit CardRunViewComponent( GameObject& owner );
        ~CardRunViewComponent() override;

        void onBeginPlay() override;

    protected:
        void destroyViews( GameObjectManager& manager ) override;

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

        PROPERTY( Transient )
        PrefabViewPool _cardViews;
        PROPERTY( Transient )
        PrefabViewPool _enemyViews;
        PROPERTY( Transient, ReadOnly, Watch = "CardRun.SelectedSlot", Tooltip = "Picked slot (0 = leftmost)" )
        int32 _selectedSlot{ 0 };
        PROPERTY( Transient )
        AxisStepEdge _pickEdge;
    };

    CardRunViewComponent::CardRunViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&CardRunViewComponent::updateView, &CardRunViewComponent::submitInput>() )
        , _cardViews{}
        , _enemyViews{}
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

    void CardRunViewComponent::destroyViews( GameObjectManager& manager )
    {
        _cardViews.destroyAll( manager );
        _enemyViews.destroyAll( manager );
    }

    void CardRunViewComponent::updateView( GameObjectManager& manager, CardRunGameModeComponent& director )
    {
        dispatchInput( manager, director );
        _selectedSlot = MathUtil::clamp( _selectedSlot, 0, MathUtil::max( 0, director.getSlotCount() - 1 ) );
        drawFrame( std::tie( _cardViews, _enemyViews ), manager, &CardRunViewComponent::showStep, manager, director );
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
        const int32 fresh = _pickEdge.consume( input.getVector2D( _moveAction )._x, kPickThreshold );
        _selectedSlot     = MathUtil::clamp( _selectedSlot + fresh, 0, MathUtil::max( 0, director.getSlotCount() - 1 ) );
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
        const int32   count  = director.getSlotCount();
        const float32 firstX = -0.5f * kCardSpacing * static_cast<float32>( count - 1 );
        const float3  cardScale{ kCardWidth, kCardThickness, kCardLength };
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
            (void)_cardViews.show( manager, _cardPrefab, AbsolutePosition{
                                                             float3{ firstX + kCardSpacing * static_cast<float32>( slot ), bPicked ? kPickedLift : 0.0f, 0.0f }
            },
                                   cardScale, 0.0f, color );
        }
        if ( director.findBattle() != nullptr )
        {
            (void)_enemyViews.show( manager, _enemyPrefab, AbsolutePosition{
                                                               float3{ 0.0f, 0.0f, kEnemyZ }
            },
                                    float3{ 1.0f, 1.0f, 1.0f }, MathUtil::kPi, _enemyColor );
        }
    }
} // namespace sw

#include "CardRunViewComponent.cpp.gen.inl"
