#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmGameModeComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Container/StructRows.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmAutoFarmerAIComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmLifeGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmVillageGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"
#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

#include "sw/config/FarmInputActions.gen.h" // 농장 미니게임 입력 맵(`game/input/harvest_valley/farm.input.xml`)의 액션 이름

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct FarmGameModeComponentInternal
        {
            static constexpr float32 kHoursPerDay = 24.0f;

            /** @brief 이 길이보다 짧은 이동 의도는 걷지 않는다(스틱 떨림) — 걸음 판정과 이동이 같은 문턱을 쓴다. */
            static constexpr float32         kMinMoveLength = MathUtil::kLooseEpsilon;
            static constexpr StateFormatDesc kStateFormat{ "FARM" };

            static constexpr float32 kRainingWetness   = 0.5f;
            static constexpr float32 kGameSecondsInDay = static_cast<float32>( constant::time::kSecondsPerDay ); ///< 판 상태 날씨의 시간 단위(하루 = 86400 게임 초, `GameStateComponent::update`)

            /** @brief 비를 정하는 날씨 값 이름입니다(날씨 카탈로그 `<Values wetness>` — 표면 젖음과 같은 값). 이 값이 반 이상이면 비다. 틱마다 읽어 한 번 만든 이름을 쓴다. */
            static const hashed_string& getWetnessValueName()
            {
                static const hashed_string name( WeatherState::kWetnessValueName );
                return name;
            }

            /** @brief 판 상태의 지금 날씨가 비인지입니다. 날씨가 없는 판이면 false 다(시작이 카탈로그를 요구하므로 없을 수 없다). */
            static bool isRaining( const GameStateComponent& state ) { return state.getWeather().computeValue( getWetnessValueName() ) >= kRainingWetness; }

            /** @brief 농부의 기력은 욕구 수치 하나다(`NeedSet`). */
            static const hashed_string& getStaminaName()
            {
                static const hashed_string name( "stamina" );
                return name;
            }
        };

        /**
         * @brief 농부 폰의 버튼입니다. 멤버마다 폰 스키마(씬의 `PawnComponent`)의 버튼 이름을 든다 — 입력 맵 묶음(팩 `*.gamesettings.xml` 의 `<inputMap path>`)의 액션 이름이다
         *        (맵 파일에서 만든 상수라 맵에 없는 이름은 컴파일되지 않는다).
         * @details 버튼은 이 줄을 고르는 데만 쓰여 서수 열거를 두지 않는다 — 버튼을 더할 때 고치는 곳은 멤버 한 줄이다(CommonStructures 의 줄 구조체).
         *          멤버 기본값을 든 구조체의 `constexpr` 상수는 감싼 형식 안에 둘 수 없어 `FarmGameModeComponentInternal` 밖에 둔다.
         */
        struct FarmButtons
        {
            const utf8* _pSeedPrevious{ FarmInputActions::kFarmSeedPrevious };
            const utf8* _pSeedNext{ FarmInputActions::kFarmSeedNext };
            const utf8* _pUse{ FarmInputActions::kFarmUse };           ///< 바라보는 타일에 도구를 쓴다.
            const utf8* _pShip{ FarmInputActions::kFarmShip };         ///< 출하함에 수확물을 모두 넣는다.
            const utf8* _pBuy{ FarmInputActions::kFarmBuy };           ///< 가게에서 고른 씨앗을 하나 산다.
            const utf8* _pSleep{ FarmInputActions::kFarmSleep };       ///< 하루를 끝낸다.
            const utf8* _pTalk{ FarmInputActions::kFarmTalk };         ///< 가까운 마을 사람에게 말을 건다(`FarmVillageGameModeComponent::talkToVillager`).
            const utf8* _pStatus{ CommonInputActions::kStatus };       ///< 상태 로그
            const utf8* _pInteract{ FarmInputActions::kFarmInteract }; ///< 가까운 지점(채집 · 낚시 · 광산 · 장치 · 가축 · 복구 · 가판대)을 쓴다(`FarmLifeGameModeComponent`)
            const utf8* _pGift{ FarmInputActions::kFarmGift };         ///< 가까운 마을 사람에게 든 것을 준다.
            const utf8* _pItemNext{ FarmInputActions::kFarmItemNext }; ///< 손에 든 것을 가방의 다음 것으로 바꾼다.
        };
        constexpr FarmButtons kFarmButtons{};
        using FarmButtonRows = StructRows<FarmButtons, const utf8*>;
    } // namespace

    struct FarmGameModeComponent::ToolOps
    {
        struct Row
        {
            const utf8*               _pButton; ///< 도구를 고르는 폰 버튼(입력 맵의 액션 이름)
            AnimationTriggerParameter _trigger; ///< `getToolTrigger`
            int32 FarmGameModeComponent::* _pStaminaCost;
            /** @brief 타일 (@p x, @p y) 에 도구를 씁니다. 기력도 로그도 없이 그만두면 비었습니다. */
            optional<FarmActionResult> ( *_use )( FarmGameModeComponent& self, int32 x, int32 y );
        };

        static optional<FarmActionResult> useHoe( FarmGameModeComponent& self, int32 x, int32 y ) { return self.requireField().till( x, y ); }

        static optional<FarmActionResult> useWateringCan( FarmGameModeComponent& self, int32 x, int32 y )
        {
            const GameStateComponent* pState = GameStateComponent::findOnOwner( self );
            FarmActionResult          result = self.requireField().water( x, y );
            const bool                bWide  = pState != nullptr && self._wideWateringFlag.isValid() && pState->getFlags().hasFlag( self._wideWateringFlag );
            if ( bWide )
            {
                // 강화한 물뿌리개는 가로 세 칸이다. 옆 칸에만 물이 닿아도 한 번 쓴 것으로 센다.
                for ( const int32 side : { x - 1, x + 1 } )
                {
                    if ( self.requireField().water( side, y ) == FarmActionResult::Done )
                        result = FarmActionResult::Done;
                }
            }
            return result;
        }

        static optional<FarmActionResult> useSeeds( FarmGameModeComponent& self, int32 x, int32 y )
        {
            GameStateComponent*  pState    = GameStateComponent::findOnOwner( self );
            InventoryComponent*  pBag      = self.findOnPlayerState<InventoryComponent>();
            const hashed_string& seed      = self.getSelectedSeed();
            const bool           bBagFound = pState != nullptr && pBag != nullptr;
            if ( bBagFound == false || pBag->requireInventory().getItemCount( seed ) <= 0 )
            {
                SW_LOG_INFO_ID( "FarmGameMode.NoLeftBuyMore", "[Farm] no %# left - buy more at the shop (B)", seed.c_str() );
                return nullopt;
            }
            const FarmActionResult result = self.requireField().plant( x, y, seed, pState->getClock().getSeasonName() );
            if ( result == FarmActionResult::Done && pBag->requireInventory().consumeItem( seed, 1 ) == false )
                SW_LOG_WARNING_ID( "FarmGameMode.PlantedWithoutSeedBag", "[Farm] planted without a seed in the bag" );
            if ( result == FarmActionResult::Done )
                self.getSoundQueue().queueEvent( self._plantSound );
            return result;
        }

        static optional<FarmActionResult> useHand( FarmGameModeComponent& self, int32 x, int32 y )
        {
            InventoryComponent* pBag = self.findOnPlayerState<InventoryComponent>();
            if ( pBag == nullptr )
                return nullopt;
            Inventory&             bag = pBag->requireInventory();
            hashed_string          produce;
            int32                  count   = 0;
            const int32            quality = self.requireField().computeHarvestQuality( x, y ); // 거두면 칸이 비므로 먼저 읽는다
            const FarmActionResult result  = self.requireField().harvest( x, y, produce, count, &bag );
            if ( result == FarmActionResult::Done && count > 0 )
            {
                const int32 added = bag.addItem( produce, count, quality );
                SW_LOG_INFO_ID( "FarmGameMode.HarvestedXBag", "[Farm] harvested %# x%# (%# into the bag, quality %#)", produce.c_str(), count, added, quality );
                self.getSoundQueue().queueEvent( self._harvestSound );
            }
            return result;
        }

        static const Row& find( FarmTool tool )
        {
            // 괭이질 클립이 묶음에 없어 괭이는 씨앗 심기와 같은 웅크린 동작을 쓴다.
            static constexpr EnumArray<FarmTool, Row> kArrRow = EnumArray<FarmTool, Row>::makeKeyed( {
                {        FarmTool::Hoe,                { FarmInputActions::kFarmTool1, "Sow", &FarmGameModeComponent::_hoeStaminaCost, &useHoe }},
                {FarmTool::WateringCan, { FarmInputActions::kFarmTool2, "Water", &FarmGameModeComponent::_wateringStaminaCost, &useWateringCan }},
                {      FarmTool::Seeds,             { FarmInputActions::kFarmTool3, "Sow", &FarmGameModeComponent::_handStaminaCost, &useSeeds }},
                {       FarmTool::Hand,          { FarmInputActions::kFarmTool4, "Harvest", &FarmGameModeComponent::_handStaminaCost, &useHand }},
            } );
            return kArrRow[tool];
        }
    };

    FarmGameModeComponent::FarmGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pCropCatalog{}
        , _pGoods{}
        , _itemCatalog{}
        , _field{}
        , _shipment{}
        , _listSeed{}
        , _arrButtonName{}
        , _arrToolButtonName{}
        , _playerPosition{ _playerStart }
        , _shippingBinPosition{}
        , _shopPosition{}
        , _autoPlay{}
        , _staminaCatalog{}
        , _lastLoggedHour{ constant::invalid_index::kInt32 }
        , _hourOfDay{ _stateSettings._clock._startHour }
        , _lastUsedTool{ FarmTool::Hoe }
        , _toolUseCount{ 0 }
        , _bRaining{ SW_FALSE }
        , _bFarmerWalking{ SW_FALSE }
        , _reserved{ 0 }
    {
        for ( const utf8* const pButtonName : FarmButtonRows::view( kFarmButtons ) )
        {
            _arrButtonName.push_back( hashed_string( pButtonName ) );
        }
        for ( size_t toolIndex = 0; toolIndex < kEnumCount<FarmTool>; ++toolIndex )
        {
            const FarmTool tool      = static_cast<FarmTool>( toolIndex );
            _arrToolButtonName[tool] = hashed_string( ToolOps::find( tool )._pButton );
        }
    }

    FarmGameModeComponent::~FarmGameModeComponent() = default;

    void FarmGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "FarmGameMode.FarmReadyWASDMove", "[Farm] farm is ready - WASD move, Space use tool, 1-4 tool (hoe/can/seeds/hand), Q/E seed, B buy, F ship, Z sleep, G interact, H gift, C next item" );
        logFarmStatus( true );
    }

    void FarmGameModeComponent::collectMinigameResult( vector<MinigameResultValue>& outListValue ) const
    {
        const GameObject* const      pPlayerState = findPlayerState();
        const WalletComponent* const pWallet      = pPlayerState != nullptr ? pPlayerState->getComponent<WalletComponent>() : nullptr;
        if ( pWallet != nullptr && _pCropCatalog.get() != nullptr ) // 밭이 열리지 못한 판은 카탈로그가 없다
            MinigameResultValue::addMoney( outListValue, pWallet->getWallet().getBalance( _pCropCatalog->getCurrency() ) - _startingGold );
    }

    void FarmGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();

        // 농부는 폰의 의도대로 움직인다. 누가 냈는지(플레이어 또는 자동 농부)는 모른다. 빙의는 틱이 끝난 뒤 플러시가 스위치에 맞춘다.
        const PawnComponent* pFarmerPawn = findFarmerPawn();
        if ( pFarmerPawn != nullptr )
            applyFarmerIntent( deltaTime, *pFarmerPawn );

        // 시간은 공유 시계를 공유 상태가 흘린다. 다음 날 2시가 되면 그 위치에서 쓰러져 아침이 된다(체력 반).
        const GameStateComponent* pState = GameStateComponent::findOnOwner( *this );
        if ( pState != nullptr )
        {
            const WorldClock& clock = pState->getClock();
            _hourOfDay              = clock.getHour();
            _bRaining               = FarmGameModeComponentInternal::isRaining( *pState ) ? SW_TRUE : SW_FALSE; // 뷰가 읽는 사본 — 날씨는 판 상태가 흘린다
            const bool bPassedOut   = _dayStarted < clock.getDay() && _passOutHour <= clock.getHour();
            if ( bPassedOut )
            {
                SW_LOG_INFO_ID( "FarmGameMode.AMFarmerPassedOut", "[Farm] it is 2 AM - the farmer passed out" );
                finishDay( true );
            }
        }
        logFarmStatus( false );
    }

    void FarmGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( FarmGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        if ( _field.has_value() == false )
        {
            SW_LOG_ERROR_ID( "FarmGameMode.StateNeedsField", "[Farm] 판이 열리기 전에는 상태를 읽고 쓰지 않는다" );
            io.fail();
            return;
        }
        FarmField::serializeSection( io, _field, _fieldWidth, _fieldHeight, *_pCropCatalog );
        io.section( FarmShippingBin::kStateFormat, [this]( StateIO& bodyIO )
        { bodyIO.value( _shipment ); } );
        // 날씨(난수 · 지금 날씨)는 판 상태가 싣는다. 농부 자리 · 기력 · 도구 · 하루는 상태 칸이다(`GameModeComponent::serializeState`).
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 밭 전체가 바뀌었다 — 뷰에는 베이스가 판 번호를 올려 알린다(`onStateApplied` · `applyReloadedAssets`).
        applyCropCatalog(); // 작물 카탈로그가 다시 읽혀 왕복했으면 가방 · 씨앗 목록도 새 판이다
        const hashed_string& stamina = FarmGameModeComponentInternal::getStaminaName();
        _needs.setValue( _staminaCatalog, stamina, _needs.getValue( stamina ) ); // 칸 사이 맞춤 — 최대는 설정이다
        if ( _needs.isMatching( _staminaCatalog ) == false )
        {
            SW_LOG_ERROR_ID( "FarmGameMode.StateStaminaMismatch", "[Farm] 저장된 기력 값이 표와 맞지 않는다" );
            io.fail();
            return;
        }
        _selectedSeedIndex = _listSeed.empty() ? 0 : MathUtil::clamp( _selectedSeedIndex, 0, static_cast<int32>( _listSeed.size() ) - 1 );
    }

    hashed_string FarmGameModeComponent::getCurrency() const
    {
        return _pCropCatalog.get() != nullptr ? _pCropCatalog->getCurrency() : hashed_string{};
    }

    int32 FarmGameModeComponent::getStamina() const
    {
        return static_cast<int32>( MathUtil::round( _needs.getValue( FarmGameModeComponentInternal::getStaminaName() ) ) );
    }

    void FarmGameModeComponent::onStateRestored( bool /*bRestored*/ )
    {
        _lastLoggedHour = constant::invalid_index::kInt32; // 상태 로그를 거르는 값이라 규칙은 읽지 않는다. 복원한 시각을 다시 찍게 비운다
    }

    bool FarmGameModeComponent::tryGetTargetTile( int32& outX, int32& outY ) const
    {
        // 판이 열리기 전에도 불린다(`FarmerViewComponent` 가 매 틱 묻는다 — 에디터 허브 시나리오에서 열기 전 틱이 계약 위반으로 멈췄다). 밭이 없으면 칸도 없다.
        if ( _field.has_value() == false )
            return false;
        const float3 target = _playerPosition + _facing * _reach;
        outX                = GridTopology::floorToCoordinate( target._x );
        outY                = GridTopology::floorToCoordinate( target._z );
        return _field->findTile( outX, outY ) != nullptr;
    }

    AbsolutePosition FarmGameModeComponent::computeTileCenter( int32 x, int32 y )
    {
        return AbsolutePosition{
            float3{ static_cast<float32>( x ) + 0.5f, 0.0f, static_cast<float32>( y ) + 0.5f }
        };
    }

    // ------------------------------------------------------------------------------
    // 데이터
    // ------------------------------------------------------------------------------
    void FarmGameModeComponent::applyCropCatalog()
    {
        _itemCatalog = _pGoods ? *_pGoods : ItemCatalog{}; // 가방이 주소를 빌린다 — 제자리에서 다시 채운다
        _pCropCatalog->fillItemCatalog( _itemCatalog, _itemStackSize );
        _listSeed.clear();
        for ( const CropDef& crop : _pCropCatalog->getCrops() )
        {
            _listSeed.push_back( crop._seedItem );
        }
    }

    bool FarmGameModeComponent::startGame()
    {
        _field.reset(); // 시작이 실패하면 밭이 없는 채로 둔다
        // 작물이 적을 수 있는 계절은 작물 파일의 루트(`seasons`)가 정한다 — 공유 캐시가 읽으므로 읽기 전에 알려 줄 자리가 없다.
        shared_ptr<const WeatherCatalog> pWeatherCatalog; // 판 상태가 연 때의 판을 쥔다 — 디렉터가 따라가지 않는다
        if ( loadRequiredSnapshot( _weatherPath, pWeatherCatalog ) == false )
            return false;
        if ( loadRequired( _cropDataPath, _pCropCatalog ) == false )
            return false;
        if ( _pCropCatalog->getCrops().empty() )
        {
            SW_LOG_ERROR_ID( "FarmGameMode.ReadButListsNo", "[Farm] %# was read but lists no crop - the farm cannot start", _cropDataPath.c_str() );
            return false;
        }
        if ( _stateSettings._clock._listSeason.empty() ) // 빈 목록은 계절 하나("Default")라 작물 계절과 맞지 않아 아무것도 자라지 않는다
        {
            SW_LOG_ERROR_ID( "FarmGameMode.NoSeasons", "[Farm] 게임 모드의 State Settings 시계에 계절이 없어 농장을 열지 않는다" );
            return false;
        }
        // 출하함과 가게는 씬에 놓인 오브젝트다(필수 참조). 에디터에서 옮기면 농부가 서는 위치가 따라온다.
        if ( tryGetObjectPosition( _shippingBin, _shippingBinPosition ) == false || tryGetObjectPosition( _shop, _shopPosition ) == false )
        {
            SW_LOG_ERROR_ID( "FarmGameMode.DirectorShippingBinShop", "[Farm] the game mode's Shipping Bin and Shop must point at objects in the scene - the farm cannot start" );
            return false;
        }
        _pGoods = BoundAssetRef<ItemCatalog>{};
        if ( _goodsDataPath.empty() == false && loadRequired( _goodsDataPath, _pGoods ) == false )
            return false;
        applyCropCatalog();
        GameStateDesc settings     = _stateSettings;
        settings._pWeatherCatalog  = std::move( pWeatherCatalog ); // 비는 판 상태 날씨다(계절 가중치 · 하루 길이 — 카탈로그 데이터)
        GameStateComponent* pState = GameStateComponent::openOnOwner( *this, settings );
        if ( pState == nullptr )
            return false; // 범위 밖(하루 길이 · 계절 날 수 등)은 판 상태가 오류를 남겼다
        InventoryDesc bagSettings;
        bagSettings._slotCount               = kBagSlotCount;
        const GameObject* const pPlayerState = requirePlayerState();
        if ( pPlayerState == nullptr )
            return false; // 까닭은 베이스가 남겼다
        InventoryComponent* pBag    = PlayerComponentUtil::openOn<InventoryComponent>( *pPlayerState, _itemCatalog, bagSettings );
        WalletComponent*    pWallet = PlayerComponentUtil::requireOn<WalletComponent>( *pPlayerState );
        if ( pBag == nullptr || pWallet == nullptr )
            return false;
        _field.emplace( _fieldWidth, _fieldHeight, *_pCropCatalog );
        if ( _field->claimLand( pState->getLand(), int2{ 0, 0 } ) == false )
        {
            SW_LOG_ERROR_ID( "FarmGameMode.LandTaken", "[Farm] the %#x%# field is outside the shared land or used by another kit - the farm cannot start", _fieldWidth, _fieldHeight );
            _field.reset();
            return false;
        }
        _shipment = FarmShippingBin{};
        // 시작 돈과 씨앗은 새 판에만 준다. 복원한 판에 덧쌓이지 않게 하기 위해서다.
        if ( pWallet->isFreshGame() )
            pWallet->getWallet().add( _pCropCatalog->getCurrency(), _startingGold );
        if ( pBag->isFreshGame() )
            (void)pBag->requireInventory().addItem( _pCropCatalog->getCrops().front()._seedItem, _startingSeedCount );
        _dayStarted     = pState->getClock().getDay();
        _hourOfDay      = pState->getClock().getHour();
        _playerPosition = _playerStart;
        _facing         = float3{ 0.0f, 0.0f, 1.0f };
        NeedDef stamina{};
        stamina._id  = FarmGameModeComponentInternal::getStaminaName();
        stamina._max = static_cast<float32>( _maxStamina );
        _staminaCatalog.clear();
        if ( _staminaCatalog.addNeed( stamina ) == false )
            return false; // 까닭은 표가 남겼다
        _needs.reset( _staminaCatalog );
        _tool = FarmTool::Hoe;
        return true;
    }

    // ------------------------------------------------------------------------------
    // 스폰(틱이 끝난 뒤, 게임 스레드)
    // ------------------------------------------------------------------------------
    void FarmGameModeComponent::onFlush( GameObjectManager& manager, bool /*bRespawnViews*/ )
    {
        // 모습은 클라이언트 모듈이 세운다 — 디렉터가 세우는 것은 자동 농부뿐이다
        PawnComponent* const pPawn = findOn<PawnComponent>( _farmer );
        if ( _autoPlay.isStale( manager, pPawn, isAutoPlayOn() ) == false )
            return;
        // 자동 농부는 빙의 전에 따를 디렉터를 받는다(세운 자리에서).
        (void)_autoPlay.sync( manager, *pPawn, isAutoPlayOn(), [this, &manager]
        {
            GameObject* const                pObject = spawnPrefab( manager, _autoFarmerPrefab, SpawnedChildKey::make( 0, 0 ), "FarmAutoFarmer" ); // 한 번에 하나라 열쇠 하나
            FarmAutoFarmerAIComponent* const pFarmer = pObject != nullptr ? pObject->getComponent<FarmAutoFarmerAIComponent>() : nullptr;
            if ( pFarmer != nullptr )
                pFarmer->linkGameMode( getOwner().getHandle() );
            return pObject;
        } );
    }

    void FarmGameModeComponent::onViewsDespawned()
    {
        _autoPlay.reset();
    }

    bool FarmGameModeComponent::hasPendingSpawn() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager != nullptr && _autoPlay.isStale( *pManager, findFarmerPawn(), isAutoPlayOn() );
    }

    const PawnComponent* FarmGameModeComponent::findFarmerPawn() const
    {
        return findOn<PawnComponent>( _farmer );
    }

    optional<PawnControllerType> FarmGameModeComponent::findFarmerControllerType() const
    {
        return ControlSystem::findControllerType( findFarmerPawn() );
    }

    // ------------------------------------------------------------------------------
    // 농부 폰의 의도(PrePhysics, 워커). 의도는 조종 시스템이 틱 전에 채웠다.
    // ------------------------------------------------------------------------------
    void FarmGameModeComponent::applyFarmerIntent( float32 deltaTime, const PawnComponent& pawn )
    {
        const ControlIntent& intent = pawn.getIntent();
        const float3         move   = intent.computeWorldMove();
        _bFarmerWalking             = float3{ move._x, 0.0f, move._z }.getLength() >= FarmGameModeComponentInternal::kMinMoveLength ? SW_TRUE : SW_FALSE;
        movePlayer( float3{ move._x, 0.0f, move._z }, deltaTime );

        // 버튼은 도구를 먼저 바꾸고 쓴다(같은 틱에 둘 다 누를 수 있다).
        optional<int32> arrButtonIndex[FarmButtonRows::kCount];
        for ( size_t buttonIndex = 0; buttonIndex < FarmButtonRows::kCount; ++buttonIndex )
        {
            arrButtonIndex[buttonIndex] = pawn.findButton( _arrButtonName[buttonIndex] );
        }
        const auto wasTriggered = [&intent, &arrButtonIndex]( const utf8* FarmButtons::* pButton )
        { return intent.wasTriggered( arrButtonIndex[FarmButtonRows::getIndex( kFarmButtons, pButton )] ); };

        for ( size_t toolIndex = 0; toolIndex < kEnumCount<FarmTool>; ++toolIndex )
        {
            const FarmTool tool = static_cast<FarmTool>( toolIndex );
            if ( intent.wasTriggered( pawn.findButton( _arrToolButtonName[tool] ) ) )
            {
                _tool = tool;
                if ( isAutoPlayOn() == false )
                {
                    SW_LOG_INFO_ID( "FarmGameMode.Tool", "[Farm] tool: %#", EnumNameCache::getEnumName( _tool ) );
                    getSoundQueue().queueEvent( _toolSelectSound );
                }
            }
        }
        if ( wasTriggered( &FarmButtons::_pSeedPrevious ) )
            selectSeed( constant::invalid_index::kInt32 );
        if ( wasTriggered( &FarmButtons::_pSeedNext ) )
            selectSeed( 1 );
        if ( wasTriggered( &FarmButtons::_pUse ) )
            useTool();
        if ( wasTriggered( &FarmButtons::_pShip ) )
            (void)shipAllProduce();
        if ( wasTriggered( &FarmButtons::_pBuy ) )
            (void)buySelectedSeed();
        if ( wasTriggered( &FarmButtons::_pSleep ) )
            finishDay( false );
        if ( wasTriggered( &FarmButtons::_pTalk ) )
        {
            // 마을 디렉터는 같은 오브젝트다. 마을이 없는 농장이면 말을 걸 사람도 없다.
            FarmVillageGameModeComponent* const pVillage = getOwner().getComponent<FarmVillageGameModeComponent>();
            if ( pVillage != nullptr )
                (void)pVillage->talkToVillager( _playerPosition ); // 아무도 없으면 아무 일도 없다
        }
        // 생활 디렉터도 같은 오브젝트다. 지점 · 생활 데이터가 없는 농장이면 아무 일도 없다.
        FarmLifeGameModeComponent* const pLife = getOwner().getComponent<FarmLifeGameModeComponent>();
        if ( pLife != nullptr )
        {
            if ( wasTriggered( &FarmButtons::_pItemNext ) )
                pLife->cycleHeld();
            if ( wasTriggered( &FarmButtons::_pInteract ) )
                (void)pLife->interact( _playerPosition );
            if ( wasTriggered( &FarmButtons::_pGift ) )
                (void)pLife->gift( _playerPosition );
        }
        if ( wasTriggered( &FarmButtons::_pStatus ) )
            logFarmStatus( true );
    }

    bool FarmGameModeComponent::tryUseStamina( int32 cost )
    {
        if ( getStamina() < cost )
        {
            SW_LOG_INFO_ID( "FarmGameMode.TooTiredPressZ", "[Farm] too tired - press Z to sleep" );
            return false;
        }
        (void)_needs.addValue( _staminaCatalog, FarmGameModeComponentInternal::getStaminaName(), static_cast<float32>( -cost ) );
        return true;
    }

    void FarmGameModeComponent::restoreStamina( int32 amount )
    {
        (void)_needs.addValue( _staminaCatalog, FarmGameModeComponentInternal::getStaminaName(), static_cast<float32>( amount ) );
    }

    void FarmGameModeComponent::waterTiles( int32 count )
    {
        FarmField& field = requireField();
        for ( int32 y = 0; y < field.getHeight(); ++y )
        {
            for ( int32 x = 0; x < field.getWidth() && count > 0; ++x )
            {
                if ( field.water( x, y ) == FarmActionResult::Done )
                {
                    --count;
                    markViewChanged();
                }
            }
        }
    }

    void FarmGameModeComponent::movePlayer( const float3& direction, float32 deltaTime )
    {
        // 길이는 걷는 속도의 비율이다(스틱을 반만 기울이면 반 속도). 1 을 넘으면(대각선 키) 1 로 자른다.
        const float32 length = direction.getLength();
        if ( length < FarmGameModeComponentInternal::kMinMoveLength )
            return;
        const float3 wanted = direction * ( _walkSpeed * deltaTime * MathUtil::min( length, 1.0f ) / length );
        const float2 step   = WalkSweep::walkOnGround( findManager(), AbsolutePosition{ _playerPosition }, float2{ wanted._x, wanted._z }, _bodyRadius );
        _playerPosition._x  = MathUtil::clamp( _playerPosition._x + step._x, -_walkMarginMin, static_cast<float32>( requireField().getWidth() ) + _walkMarginMax );
        _playerPosition._z  = MathUtil::clamp( _playerPosition._z + step._y, -_walkMarginMin, static_cast<float32>( requireField().getHeight() ) + _walkMarginMax );
        // 네 방향으로 맞춘다. 대각선이면 더 큰 축을 쓴다.
        if ( MathUtil::abs( direction._x ) > MathUtil::abs( direction._z ) )
            _facing = float3{ direction._x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f };
        else
            _facing = float3{ 0.0f, 0.0f, direction._z > 0.0f ? 1.0f : -1.0f };
    }

    // ------------------------------------------------------------------------------
    // 행동
    // ------------------------------------------------------------------------------
    void FarmGameModeComponent::useTool()
    {
        int32 x = 0;
        int32 y = 0;
        if ( tryGetTargetTile( x, y ) == false )
            return;
        const int32 cost = getToolStaminaCost( _tool );
        if ( getStamina() < cost )
        {
            SW_LOG_INFO_ID( "FarmGameMode.TooTiredPressZ", "[Farm] too tired - press Z to sleep" );
            return;
        }

        const optional<FarmActionResult> used = ToolOps::find( _tool )._use( *this, x, y );
        if ( used.has_value() == false )
            return;
        const FarmActionResult result = *used;
        if ( result == FarmActionResult::Done )
        {
            (void)_needs.addValue( _staminaCatalog, FarmGameModeComponentInternal::getStaminaName(), static_cast<float32>( -cost ) );
            _lastUsedTool = _tool;
            ++_toolUseCount;
            markViewChanged();
        }
        else if ( isAutoPlayOn() == false )
        {
            SW_LOG_INFO_ID( "FarmGameMode.ToolUsed", "[Farm] %# at (%#, %#): %#", EnumNameCache::getEnumName( _tool ), x, y, EnumNameCache::getEnumName( result ) );
        }
    }

    int32 FarmGameModeComponent::shipAllProduce()
    {
        if ( isNearShippingBin() == false )
        {
            SW_LOG_INFO_ID( "FarmGameMode.StandNextShippingBin", "[Farm] stand next to the shipping bin to ship" );
            return 0;
        }
        InventoryComponent* pBag = findOnPlayerState<InventoryComponent>();
        if ( pBag == nullptr )
            return 0;
        Inventory& bag     = pBag->requireInventory();
        int32      shipped = 0;
        for ( const CropDef& crop : _pCropCatalog->getCrops() )
        {
            const int32 count = bag.getItemCount( crop._produceItem );
            if ( count > 0 && _shipment.shipItem( bag, crop._produceItem, count ) )
                shipped += count;
        }
        if ( _pGoods )
        {
            // 값이 0 인 물건(꽃다발 · 반지 · 사료)은 팔지 않는다
            for ( const ItemDef& good : _pGoods->getAll() )
            {
                const int32 count = good._value > 0 ? bag.getItemCount( good._id ) : 0;
                if ( count > 0 && _shipment.shipItem( bag, good._id, count ) )
                    shipped += count;
            }
        }
        if ( shipped > 0 )
        {
            SW_LOG_INFO_ID( "FarmGameMode.ShippedItemsPaidTonight", "[Farm] shipped %# items - paid tonight", shipped );
            SW_LOG_INFO_ID( "FarmGameMode.ShippingBinHolds", "[Farm] the shipping bin holds %# items until tonight", _shipment.getShippedItemCount() );
            getSoundQueue().queueEvent( _shipSound );
        }
        return shipped;
    }

    bool FarmGameModeComponent::buySelectedSeed()
    {
        if ( isNearShop() == false )
        {
            SW_LOG_INFO_ID( "FarmGameMode.StandNextShopBuy", "[Farm] stand next to the shop to buy seeds" );
            return false;
        }
        const CropDef* pCrop = _pCropCatalog->findCropBySeed( getSelectedSeed() );
        if ( pCrop == nullptr )
            return false;
        InventoryComponent* pBag    = findOnPlayerState<InventoryComponent>();
        WalletComponent*    pWallet = findOnPlayerState<WalletComponent>();
        if ( pBag == nullptr || pWallet == nullptr )
            return false;
        Inventory& bag    = pBag->requireInventory();
        Wallet&    wallet = pWallet->getWallet();
        if ( bag.hasRoomFor( pCrop->_seedItem, 1 ) == false )
        {
            SW_LOG_INFO_ID( "FarmGameMode.BagFullNoRoom", "[Farm] the bag is full - no room for %#", pCrop->_seedItem.c_str() );
            return false;
        }
        if ( wallet.trySpend( _pCropCatalog->getCurrency(), pCrop->_seedPrice ) == false )
        {
            SW_LOG_INFO_ID( "FarmGameMode.NotEnoughGoldG", "[Farm] not enough gold for %# (%#G)", pCrop->_seedItem.c_str(), pCrop->_seedPrice );
            return false;
        }
        (void)bag.addItem( pCrop->_seedItem, 1 );
        SW_LOG_INFO_ID( "FarmGameMode.BoughtGGLeft", "[Farm] bought %# (%#G) - %#G left", pCrop->_seedItem.c_str(), pCrop->_seedPrice, wallet.getBalance( _pCropCatalog->getCurrency() ) );
        return true;
    }

    void FarmGameModeComponent::finishDay( bool bPassedOut )
    {
        GameStateComponent* pState  = GameStateComponent::findOnOwner( *this );
        WalletComponent*    pWallet = findOnPlayerState<WalletComponent>();
        if ( pState == nullptr || pWallet == nullptr )
            return;
        WorldClock&         clock        = pState->getClock();
        const int64         earned       = _shipment.settleShipping( *_pCropCatalog, pWallet->getWallet(), _pGoods.get() );
        const hashed_string seasonBefore = clock.getSeasonName();
        const float32       hoursBefore  = static_cast<float32>( clock.getDay() ) * FarmGameModeComponentInternal::kHoursPerDay + clock.getHour();
        // 수면. 다음 날 아침이 된다. 시계를 감아 아침을 지난 채 쓰러지면 그 밤은 이미 지났다 — 하루를 더 넘기지 않는다.
        const bool bMorningPassed = bPassedOut && _stateSettings._clock._startHour <= clock.getHour();
        if ( bMorningPassed == false )
            clock.advanceToHour( _stateSettings._clock._startHour );
        _dayStarted              = clock.getDay();
        _hourOfDay               = clock.getHour();
        const bool bSeasonChange = clock.getSeasonName() != seasonBefore;
        // 잠은 시계를 건너뛴다 — 판 상태 날씨도 같은 시간만큼 흘린다(틱으로는 흐르지 않은 몫). 오늘 비는 그 날씨가 정한다(계절 가중치는 카탈로그 데이터).
        const float32 sleptHours = static_cast<float32>( clock.getDay() ) * FarmGameModeComponentInternal::kHoursPerDay + clock.getHour() - hoursBefore;
        (void)pState->getWeather().update( sleptHours * FarmGameModeComponentInternal::kGameSecondsInDay / FarmGameModeComponentInternal::kHoursPerDay, clock.getSeasonName() );
        const bool bRaining = FarmGameModeComponentInternal::isRaining( *pState );
        _bRaining           = bRaining ? SW_TRUE : SW_FALSE;
        requireField().advanceDay( clock.getSeasonName(), bRaining );
        if ( _sprinklerFlag.isValid() && pState->getFlags().hasFlag( _sprinklerFlag ) )
        {
            for ( const int2& cell : _listSprinklerTile )
            {
                requireField().waterAround( cell );
            }
        }
        markViewChanged();
        _needs.setValue( _staminaCatalog, FarmGameModeComponentInternal::getStaminaName(), static_cast<float32>( bPassedOut ? _maxStamina / 2 : _maxStamina ) );
        _playerPosition = _playerStart;
        _facing         = float3{ 0.0f, 0.0f, 1.0f };
        SW_LOG_INFO_ID( "FarmGameMode.GoodMorningYearShipped", "[Farm] good morning - %# %#, year %# · shipped for %#G · gold %#G · %#%#", clock.getSeasonName().c_str(), clock.getDayOfSeason(),
                        clock.getYear(), earned, pWallet->getWallet().getBalance( _pCropCatalog->getCurrency() ), bRaining ? "rain" : "sunny",
                        bSeasonChange ? " · a new season - out-of-season crops withered" : "" );
        _lastLoggedHour = constant::invalid_index::kInt32;
    }

    void FarmGameModeComponent::selectSeed( int32 offset )
    {
        if ( _listSeed.empty() )
            return;
        const int32 count  = static_cast<int32>( _listSeed.size() );
        _selectedSeedIndex = MathUtil::wrapIndex( _selectedSeedIndex + offset, count );
        if ( isAutoPlayOn() )
            return; // 자동 농부는 씨앗을 하나씩 넘겨 가며 고른다. 그 줄은 로그에 남기지 않는다.
        const CropDef*            pCrop  = _pCropCatalog->findCropBySeed( getSelectedSeed() );
        const GameStateComponent* pState = GameStateComponent::findOnOwner( *this );
        const InventoryComponent* pBag   = findOnPlayerState<InventoryComponent>();
        SW_LOG_INFO_ID( "FarmGameMode.SeedG", "[Farm] seed: %# (have %#, %#G)%#", getSelectedSeed().c_str(), pBag != nullptr ? pBag->requireInventory().getItemCount( getSelectedSeed() ) : 0,
                        pCrop != nullptr ? pCrop->_seedPrice : 0, pCrop != nullptr && pState != nullptr && pCrop->canGrowIn( pState->getClock().getSeasonName() ) ? "" : " - not this season" );
    }

    void FarmGameModeComponent::logFarmStatus( bool bForce )
    {
        const GameStateComponent* pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr )
            return;
        const WorldClock& clock       = pState->getClock();
        const int32       hour        = clock.getWholeHour();
        const bool        bReportHour = hour != _lastLoggedHour && hour % 6 == 0;
        if ( bForce == false && bReportHour == false )
            return; // 매 프레임 오는 곳이다 — 플레이어 상태 찾기는 로그를 남길 때만 한다
        const InventoryComponent* pBag              = findOnPlayerState<InventoryComponent>();
        const WalletComponent*    pWallet           = findOnPlayerState<WalletComponent>();
        const bool                bPlayerStateFound = pBag != nullptr && pWallet != nullptr;
        if ( bPlayerStateFound == false )
            return;
        _lastLoggedHour      = hour;
        const CropDef* pCrop = _pCropCatalog->findCropBySeed( getSelectedSeed() );
        SW_LOG_INFO_ID( "FarmGameMode.YGoldGStamina", "[Farm] %# %# Y%# %#:%# · gold %#G · stamina %#/%# · tool %# · seed %# x%# · crops %# (ready %#)", clock.getSeasonName().c_str(),
                        clock.getDayOfSeason(), clock.getYear(), hour, clock.getMinute(), pWallet->getWallet().getBalance( _pCropCatalog->getCurrency() ), getStamina(), _maxStamina,
                        EnumNameCache::getEnumName( _tool ), pCrop != nullptr ? pCrop->_name.c_str() : "-", pBag->requireInventory().getItemCount( getSelectedSeed() ),
                        requireField().getCropCount(), requireField().getReadyCount() );
    }

    bool FarmGameModeComponent::isNearShippingBin() const
    {
        return float3::getHorizontalDistance( _playerPosition, _shippingBinPosition._value ) < _nearDistance;
    }

    bool FarmGameModeComponent::isNearShop() const
    {
        return float3::getHorizontalDistance( _playerPosition, _shopPosition._value ) < _nearDistance + 0.5f;
    }

    const hashed_string& FarmGameModeComponent::getSelectedSeed() const
    {
        static const hashed_string kNoSeed{};
        if ( _listSeed.empty() )
            return kNoSeed;
        return _listSeed[static_cast<size_t>( MathUtil::clamp( _selectedSeedIndex, 0, static_cast<int32>( _listSeed.size() ) - 1 ) )];
    }

    int32 FarmGameModeComponent::getToolStaminaCost( FarmTool tool ) const
    {
        return this->*ToolOps::find( tool )._pStaminaCost;
    }

    const AnimationTriggerParameter& FarmGameModeComponent::getToolTrigger( FarmTool tool )
    {
        return ToolOps::find( tool )._trigger;
    }

    bool FarmGameModeComponent::tryGetObjectPosition( GameObjectHandle handle, AbsolutePosition& outPosition ) const
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pObject  = pManager != nullptr ? pManager->resolveGameObject( handle ) : nullptr;
        const SceneComponent*    pScene   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return false;
        outPosition = AbsolutePosition{ pManager->getWorldOrigin().toAbsolute( pScene->getWorldPosition() ) }; // 밭 시뮬레이션은 절대 자리로 돈다
        return true;
    }
} // namespace sw
