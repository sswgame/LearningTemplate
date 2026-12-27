#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Simulation/Restaurant/Client/RestaurantHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Simulation/Restaurant/Component/RestaurantGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameModeInput;
    class GameObjectManager;
    class RestaurantGameModeComponent;
    class RestaurantHUDViewModel;

    /**
     * @class RestaurantCounterComponent
     * @brief 줄 고르기 · 사기 · 가격 올리기 · 내리기 · 열기와 다음 날을 디렉터 명령으로 넘기고 식당을 그립니다.
     */
    REFLECT( Category = "Restaurant", DisplayName = "Restaurant Counter",
             Tooltip = "Client side of a Restaurant run: sends commands to the Restaurant Game Mode on the same object, draws the seats and the kitchen and fills the HUD" )
    class RestaurantCounterComponent : public GameModeViewComponent
    {
    private:
        // 모습의 크기(m)와 입력 문턱입니다.
        static constexpr float3  kSeatSize     = float3( 0.7f, 0.4f, 0.7f );
        static constexpr float3  kBodyScale    = float3( 1.0f, 1.0f, 1.0f );
        static constexpr float3  kOrderSize    = float3( 0.3f, 1.1f, 0.3f ); ///< 주방 선반 위로 솟는 높이
        static constexpr float3  kReadySize    = float3( 0.6f, 1.3f, 0.6f );
        static constexpr float32 kRowOffset    = 2.0f; ///< 줄(문 앞) · 주방을 자리 줄에서 띄우는 거리
        static constexpr float32 kRowThreshold = 0.5f; ///< 축이 이보다 기울어야 고른 줄을 옮긴다(스틱 떨림을 고르기로 읽지 않게)
        static constexpr int32   kPriceChange  = 1;    ///< 한 번 누를 때 바꾸는 가격 단계

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit RestaurantCounterComponent( GameObject& owner );
        ~RestaurantCounterComponent() override;

        void onBeginPlay() override;

    protected:
        /** @brief 세운 모습을 지웁니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 HUD · 그리기를 합니다. */
        void updateCounter( GameObjectManager& manager, RestaurantGameModeComponent& director );
        void submitInput( const GameModeInput& input, RestaurantGameModeComponent& director );
        void updateHUD( const RestaurantGameModeComponent& director );
        /** @brief 자리 · 손님 · 주문을 그립니다. */
        void draw( const RestaurantGameModeComponent& director, GameObjectManager& manager );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that changes the chosen row (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Buy Action", Tooltip = "InputMap action that buys the chosen ingredient (required)" )
        hashed_string _buyAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Price Up Action", Tooltip = "InputMap action that raises the price of the chosen dish (required)" )
        hashed_string _priceUpAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Price Down Action", Tooltip = "InputMap action that lowers the price of the chosen dish (required)" )
        hashed_string _priceDownAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Station Action", Tooltip = "InputMap action that adds a cooking station for the chosen dish (required)" )
        hashed_string _stationAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Open Action", Tooltip = "InputMap action that opens the day, or starts the next one after closing (required)" )
        hashed_string _openAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Menu Action", Tooltip = "InputMap action that puts the chosen dish on or off the menu (required)" )
        hashed_string _menuAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Hire Action", Tooltip = "InputMap action that hires one more cook (required)" )
        hashed_string _hireAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Fire Action", Tooltip = "InputMap action that fires the last hired staff member (required)" )
        hashed_string _fireAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Reserve Action", Tooltip = "InputMap action that lets in a reserved guest of the chosen type while open (required)" )
        hashed_string _reserveAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Supply Action", Tooltip = "InputMap action that takes the daily supply items of the chosen ingredient (required)" )
        hashed_string _supplyAction{};
        PROPERTY( Category = "View", DisplayName = "Seat Origin", Tooltip = "Absolute ground-plane position (X, Z) of the first seat" )
        float2 _seatOrigin{ 0.0f, 0.0f };
        PROPERTY( Category = "View", DisplayName = "Seat Spacing", Min = 0.1, Units = m )
        float32 _seatSpacing{ 1.5f };

        PROPERTY( Required, Category = "View", DisplayName = "Body Prefab", Tooltip = "Prefab with one mesh, feet at its origin and one metre tall, spawned for every body the view shows" )
        AssetRef<PrefabAsset> _bodyPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Marker Prefab", Tooltip = "One-metre cube prefab, spawned for every marker the view shows" )
        AssetRef<PrefabAsset> _markerPrefab{};
        PROPERTY( Required, Category = "Look", DisplayName = "Seat Color" )
        SRGBColor _seatColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Waiting Color" )
        SRGBColor _waitingColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Eating Color" )
        SRGBColor _eatingColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Queue Color" )
        SRGBColor _queueColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Order Color" )
        SRGBColor _orderColor{};

        PROPERTY( Transient )
        PrefabViewPool _bodies;
        PROPERTY( Transient )
        PrefabViewPool _markers;
        PROPERTY( Transient )
        int32 _row; ///< 고른 줄(재료 · 요리)
        PROPERTY( Transient )
        AxisStepEdge _rowEdge; ///< 놓아야 다음 줄을 고른다
    };

    RestaurantCounterComponent::RestaurantCounterComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&RestaurantCounterComponent::updateCounter, &RestaurantCounterComponent::submitInput>() )
        , _bodies{}
        , _markers{}
        , _row{ 0 }
        , _rowEdge{}
    {
    }

    RestaurantCounterComponent::~RestaurantCounterComponent() = default;

    void RestaurantCounterComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _row = 0;
        _rowEdge.reset();
    }

    void RestaurantCounterComponent::destroyViews( GameObjectManager& manager )
    {
        _bodies.destroyAll( manager );
        _markers.destroyAll( manager );
    }

    void RestaurantCounterComponent::updateCounter( GameObjectManager& manager, RestaurantGameModeComponent& director )
    {
        dispatchInput( manager, director );
        updateHUD( director );
        drawFrame( std::tie( _bodies, _markers ), manager, &RestaurantCounterComponent::draw, director, manager );
    }

    void RestaurantCounterComponent::submitInput( const GameModeInput& input, RestaurantGameModeComponent& director )
    {
        const int32 fresh = _rowEdge.consume( input.getVector2D( _moveAction )._x, kRowThreshold );
        // 한 줄이 재료 번호이자 요리 번호다. 줄 수를 둘 중 긴 쪽으로 해야 요리가 재료보다 많은 식당도 뒤 요리를 고른다(짧은 쪽 번호 밖은 디렉터가 거절한다).
        const RestaurantCatalog* const pCatalog  = director.findCatalog();
        const size_t                   dishCount = pCatalog != nullptr ? pCatalog->getDishes().size() : 0;
        const int32                    rowCount  = static_cast<int32>( MathUtil::max( director.getIngredients().size(), dishCount ) ); // 열린 판은 재료가 하나 이상이다
        _row                                     = rowCount > 0 ? MathUtil::wrapIndex( _row + fresh, rowCount ) : 0;                   // 판이 열리기 전에는 줄이 없다
        // 지금 단계에 맞지 않거나 돈이 모자란 명령은 디렉터가 거절하고 판은 그대로다.
        if ( input.wasActionTriggered( _buyAction ) )
            (void)director.submitBuy( _row );
        if ( input.wasActionTriggered( _priceUpAction ) )
            (void)director.submitPriceChange( _row, kPriceChange );
        if ( input.wasActionTriggered( _priceDownAction ) )
            (void)director.submitPriceChange( _row, -kPriceChange );
        if ( input.wasActionTriggered( _stationAction ) )
            (void)director.submitAddStation( _row );
        if ( input.wasActionTriggered( _menuAction ) )
            (void)director.submitToggleDish( _row );
        if ( input.wasActionTriggered( _hireAction ) )
            (void)director.submitHire();
        if ( input.wasActionTriggered( _fireAction ) )
            (void)director.submitFire();
        if ( input.wasActionTriggered( _reserveAction ) )
            (void)director.submitReserve( _row );
        if ( input.wasActionTriggered( _supplyAction ) )
            (void)director.submitSupply( _row );
        if ( input.wasActionTriggered( _openAction ) )
            (void)( director.getPhase() == RestaurantPhase::Closed ? director.submitNextDay() : director.submitOpen() );
    }

    void RestaurantCounterComponent::updateHUD( const RestaurantGameModeComponent& director )
    {
        const RestaurantCatalog* const pCatalog = director.findCatalog();
        if ( pCatalog == nullptr )
            return;
        RestaurantHUDViewModel&     hud        = ensureHUDViewModel<RestaurantHUDViewModel>();
        const RestaurantSimulation& simulation = director.getSimulation();
        hud.setPhase( director.getPhase(), director.getMatchResult() );
        hud.set( hud._day, director.getDay() );
        hud.set( hud._dayCount, director.getDayCount() );
        hud.set( hud._gold, director.getGold() );
        hud.set( hud._totalProfit, director.getTotalProfit() );
        hud.set( hud._targetProfit, director.getTargetProfit() );
        hud.set( hud._reputation, simulation.getReputation() );
        hud.set( hud._cookLevel, simulation.findBestCookLevel() );
        hud.set( hud._hour, simulation.getCurrentHour() );
        hud.set( hud._servedCount, simulation.getToday()._served );
        hud.set( hud._seatedCount, simulation.countOccupiedSeats() );
        const vector<DishDef>& listDish        = pCatalog->getDishes();
        const size_t           row             = static_cast<size_t>( _row );
        const int32            ingredientCount = row < director.getIngredients().size() ? director.requirePantry().getItemCount( director.getIngredients()[row].key() ) : 0;
        const bool             bDishRow        = row < listDish.size();
        hud.set( hud._dishName, bDishRow ? string_view{ listDish[row]._name } : string_view{} );
        hud.set( hud._price, bDishRow ? static_cast<int32>( simulation.getMenuPrice( listDish[row]._id ) ) : 0 );
        hud.set( hud._ingredientCount, ingredientCount );
    }

    void RestaurantCounterComponent::draw( const RestaurantGameModeComponent& director, GameObjectManager& manager )
    {
        const AbsolutePosition first{
            float3::fromHorizontal( _seatOrigin ) };
        for ( int32 seat = 0; seat < director.getSettings()._seatCount; ++seat )
        {
            _markers.showStanding( manager, _markerPrefab, first + float3( static_cast<float32>( seat ) * _seatSpacing, 0.0f, 0.0f ), kSeatSize, _seatColor );
        }
        float32 queueX = 0.0f;
        for ( const RestaurantCustomer& customer : director.getSimulation().getCustomers() )
        {
            if ( customer._seat >= 0 )
            {
                const float3 offset( static_cast<float32>( customer._seat ) * _seatSpacing, kSeatSize._y, 0.0f ); // 의자에 앉는다
                (void)_bodies.show( manager, _bodyPrefab, first + offset, kBodyScale, 0.0f, customer._state == CustomerState::Eating ? _eatingColor : _waitingColor );
            }
            else if ( customer._state == CustomerState::Queued )
            {
                (void)_bodies.show( manager, _bodyPrefab, first + float3( queueX, 0.0f, -kRowOffset ), kBodyScale, 0.0f, _queueColor ); // 실패는 배치가 한 번 알린다
                queueX += _seatSpacing;
            }
        }
        float32 orderX = 0.0f;
        for ( const KitchenOrder& order : director.getSimulation().getOrders() )
        {
            const float3 size = order._bReady == SW_TRUE ? kReadySize : kOrderSize; // 다 된 요리는 크게
            _markers.showStanding( manager, _markerPrefab, first + float3( orderX, 0.0f, kRowOffset ), size, _orderColor );
            orderX += _seatSpacing;
        }
    }
} // namespace sw

#include "RestaurantCounterComponent.cpp.gen.inl"
