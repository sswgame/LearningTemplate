#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/Component/ExtractionRaidGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ExtractionRaidViewComponent
     * @brief 출격 · 탈출 판의 클라이언트 쪽입니다. 입력을 디렉터에 내고 땅 · 기지 · 탈출구 · 벽 · 상자 · 플레이어와 시야 원뿔의 가장자리, 시야 안의 봇, 전리품이 남은 주검을 보입니다.
     * @details 시야 밖이거나 벽에 가린 산 봇은 그리지 않는다(규칙이 겨눌 수 없는 것과 같은 판정 `ExtractionRaidRun::isBotVisible`). 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둡니다.
     *          HUD 글은 현지화 메시지(`ExtractionRaid.*`, 엔진 표)이고 공용 HUD 문서 `run_hud` 의 글 위젯이 그릴 때 푼다.
     *          글은 글을 만드는 값(`HUDKey`)이 바뀐 프레임에만 다시 짠다(`WesternRiderViewComponent` 의 무법자 글과 같은 꼴).
     */
    REFLECT( Category = "ExtractionRaid", DisplayName = "Extraction Raid View", Tooltip = "Client side of an extraction raid: shows the base, exits, crates, the player's vision cone and the bots inside it, and sends input" )
    class ExtractionRaidViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kFlatHeight  = 0.05f;
        static constexpr float32 kCrateSize   = 0.8f;
        static constexpr float32 kWallHeight  = 1.6f;
        static constexpr float32 kMarkerSize  = 0.2f;
        static constexpr float32 kConeSpacing = 2.0f; ///< 원뿔 가장자리 표지 사이(m)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit ExtractionRaidViewComponent( GameObject& owner );
        ~ExtractionRaidViewComponent() override;

    private:
        void updateView( GameObjectManager& manager, ExtractionRaidGameModeComponent& director );
        void submitInput( const GameModeInput& input, ExtractionRaidGameModeComponent& director );
        void showRaid( GameObjectManager& manager, const ExtractionRaidGameModeComponent& director );
        void showFlat( GameObjectManager& manager, const float2& center, const float2& size, float32 height, const SRGBColor& color );
        void showConeEdge( GameObjectManager& manager, const ExtractionRaidRun& run, float32 range, float32 angle );
        void updateHUD( const ExtractionRaidGameModeComponent& director );

        /** @brief HUD 글 세 줄을 만드는 값들입니다. 같으면 글도 같아서 프레임마다 현지화 메시지를 다시 짜지 않습니다. 단계에 쓰이지 않는 칸은 초기값입니다. */
        struct HUDKey
        {
            ExtractionRaidPhase      _phase{ ExtractionRaidPhase::Base };
            ExtractionRaidResult     _result{ ExtractionRaidResult::Ongoing };
            QuestStatus              _questStatus{ QuestStatus::NotStarted };
            hashed_string            _selectedItem{}; ///< 기지에서 고른 칸의 아이템(빈 칸이거나 아이템 표에 없으면 빈 이름)
            ExtractionRaidRun::Offer _offer{};        ///< 기지에서 고른 거래. `_id` 가 비면 거래를 고르지 않았다
            int64                    _money{ 0 };
            int32                    _offerValue{ 0 }; ///< 산 것의 값, 의뢰의 지금 단계에서 센 수
            int32                    _offerNeed{ 0 };  ///< 의뢰의 지금 단계가 세야 하는 수
            int32                    _health{ 0 };
            int32                    _bleedCount{ 0 };
            int32                    _armorTier{ 0 };
            int32                    _bagCount{ 0 };
            int32                    _vaultCount{ 0 };
            int32                    _selectedCount{ 0 };
            int32                    _raidSeconds{ 0 };
            int32                    _roundCount{ 0 };
            int32                    _visibleCount{ 0 };
            int32                    _keptCount{ 0 };
            int32                    _lostCount{ 0 };
            bool                     _bExtractHold{ false };
            bool                     _bBetterGear{ false };

            bool operator==( const HUDKey& other ) const
            {
                const bool bSameStatus = _phase == other._phase && _health == other._health && _bleedCount == other._bleedCount && _armorTier == other._armorTier && _bagCount == other._bagCount;
                const bool bSameBase   = _selectedItem == other._selectedItem && _selectedCount == other._selectedCount && _vaultCount == other._vaultCount;
                const bool bSameOffer  = _offer._id == other._offer._id && _offer._type == other._offer._type && _money == other._money && _offerValue == other._offerValue;
                const bool bSameQuest  = _offerNeed == other._offerNeed && _questStatus == other._questStatus;
                const bool bSameRaid   = _raidSeconds == other._raidSeconds && _roundCount == other._roundCount && _visibleCount == other._visibleCount && _bExtractHold == other._bExtractHold && _bBetterGear == other._bBetterGear;
                const bool bSameResult = _result == other._result && _keptCount == other._keptCount && _lostCount == other._lostCount;
                return bSameStatus && bSameBase && bSameOffer && bSameQuest && bSameRaid && bSameResult;
            }
        };
        /** @brief 지금 판에서 HUD 글을 만드는 값을 모읍니다. */
        HUDKey makeHUDKey( const ExtractionRaidRun& run ) const;
        /** @brief 단계마다 HUD 값을 모으고 글을 짜는 표입니다(정의는 아래). 단계를 더하면 그 표에 한 줄을 더합니다. */
        struct PhaseOps;
        /** @brief 거래 종류마다 HUD 값을 적고 글을 짜는 표입니다(정의는 아래). 종류를 더하면 그 표에 한 줄을 더합니다. */
        struct OfferOps;
        /** @brief @p key 의 값으로 글 세 줄(`_statusLine` · `_choiceLine` · `_promptLine`)을 짭니다. 푸는 것은 글 위젯이다. */
        void formatHUD( const HUDKey& key, const ExtractionRaidCounter& counter, const ItemCatalog& items );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Fire Action" )
        hashed_string _fireAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Interact Action", Tooltip = "Base: take the selected stash slot, or do the selected counter trade. Raid: loot the crate or the fallen bot in reach" )
        hashed_string _interactAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Heal Action" )
        hashed_string _healAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Store Action", Tooltip = "Base: put the last bag slot back into the stash" )
        hashed_string _storeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Cursor Action", Tooltip = "Base: select the next filled stash slot or counter trade" )
        hashed_string _cursorAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Equip Action", Tooltip = "Wear the best armor or gun in the bag, or take worn gear off when the bag holds none better" )
        hashed_string _equipAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Sell Action", Tooltip = "Base: sell the selected stash slot at the counter shop" )
        hashed_string _sellAction{};
        PROPERTY( Category = "View", DisplayName = "Fighter Prefab", Required )
        AssetRef<PrefabAsset> _fighterPrefab{};
        PROPERTY( Category = "View", DisplayName = "Block Prefab", Required )
        AssetRef<PrefabAsset> _blockPrefab{};
        PROPERTY( Category = "View", DisplayName = "Ground Center", Units = m, Meta = "Shape=None" )
        float2 _groundCenter{ 0.0f, 0.0f };
        PROPERTY( Category = "View", DisplayName = "Ground Size", Units = m, Meta = "Shape=None" )
        float2 _groundSize{ 40.0f, 40.0f };
        PROPERTY( Required, Category = "View", DisplayName = "Ground Color" )
        SRGBColor _groundColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Base Color" )
        SRGBColor _baseColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Exit Color" )
        SRGBColor _exitColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Wall Color" )
        SRGBColor _wallColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Crate Color" )
        SRGBColor _crateColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Bot Color" )
        SRGBColor _botColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Alerted Bot Color" )
        SRGBColor _alertedColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Fallen Bot Color" )
        SRGBColor _fallenColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Cone Color" )
        SRGBColor _coneColor{};

        PROPERTY( NoSave )
        PrefabViewPool _fighterViews;
        PROPERTY( NoSave )
        PrefabViewPool _blockViews;
        PROPERTY( NoSave )
        HUDKey _hudKey; ///< 아래 세 줄을 만든 값
        PROPERTY( NoSave )
        string _statusLine; ///< 마지막으로 푼 글(뷰모델이 새로 생겨도 이 글을 다시 쓴다)
        PROPERTY( NoSave )
        string _choiceLine;
        PROPERTY( NoSave )
        string _promptLine;
        PROPERTY( NoSave )
        uint8 _bHUDCached : 1;
    };

    struct ExtractionRaidViewComponent::OfferOps
    {
        struct Row
        {
            void ( *_fill )( const ExtractionRaidRun& run, const ExtractionRaidRun::Offer& offer, HUDKey& inoutKey ); ///< 그 거래의 글에만 드는 값을 적는다
            string ( *_format )( const HUDKey& key, const ExtractionRaidCounter& counter, const ItemCatalog& items );
        };

        static void fillBuy( const ExtractionRaidRun& run, const ExtractionRaidRun::Offer& offer, HUDKey& inoutKey )
        {
            inoutKey._offerValue = run.findShops()->computeBuyPrice( run.getShopID(), offer._id ).value_or( 0 );
        }

        static string formatBuy( const HUDKey& key, const ExtractionRaidCounter&, const ItemCatalog& items )
        {
            const ItemDef* const pDef = items.find( key._offer._id );
            return pDef == nullptr ? string{}
                                   : SW_LOCALIZED_MESSAGE( "ExtractionRaid", "OfferBuy" ).addKey( "item", pDef->_name ).addInteger( "price", key._offerValue ).addInteger( "money", key._money ).str();
        }

        static void fillCraft( const ExtractionRaidRun&, const ExtractionRaidRun::Offer&, HUDKey& ) {}

        static string formatCraft( const HUDKey& key, const ExtractionRaidCounter& counter, const ItemCatalog& items )
        {
            const RecipeDef* const pRecipe = counter._pRecipes->find( key._offer._id );
            const ItemDef* const   pDef    = pRecipe != nullptr && pRecipe->_outputs.isEmpty() == false ? items.find( pRecipe->_outputs.getItems().front()._item.key() ) : nullptr;
            return pDef == nullptr ? string{} : SW_LOCALIZED_MESSAGE( "ExtractionRaid", "OfferCraft" ).addKey( "item", pDef->_name ).addInteger( "money", key._money ).str();
        }

        static void fillQuest( const ExtractionRaidRun& run, const ExtractionRaidRun::Offer& offer, HUDKey& inoutKey )
        {
            const QuestLog& quests              = run.getStash().getQuests();
            inoutKey._questStatus               = quests.getStatus( offer._id );
            const QuestStep* const     pStage   = quests.findCurrentStage( offer._id );
            const QuestProgress* const pDone    = quests.findProgress( offer._id );
            const bool                 bNoStage = pStage == nullptr || pDone == nullptr;
            if ( inoutKey._questStatus != QuestStatus::Active || bNoStage )
                return;
            for ( size_t index = 0; index < pStage->_listObjective.size(); ++index )
            {
                inoutKey._offerValue += pDone->_listCount[index];
                inoutKey._offerNeed += pStage->_listObjective[index]._count;
            }
        }

        static string formatQuest( const HUDKey& key, const ExtractionRaidCounter& counter, const ItemCatalog& )
        {
            const QuestDef* const pQuest = counter._pQuests->find( key._offer._id );
            if ( pQuest == nullptr )
                return string{};
            const string_view name = pQuest->_name.empty() ? pQuest->_id.view() : string_view{ pQuest->_name };
            if ( key._questStatus == QuestStatus::Active )
                return SW_LOCALIZED_MESSAGE( "ExtractionRaid", "OfferQuestActive" ).addKey( "quest", name ).addInteger( "done", key._offerValue ).addInteger( "need", key._offerNeed ).str();
            if ( key._questStatus == QuestStatus::Completed )
                return SW_LOCALIZED_MESSAGE( "ExtractionRaid", "OfferQuestDone" ).addKey( "quest", name ).addInteger( "money", key._money ).str();
            return SW_LOCALIZED_MESSAGE( "ExtractionRaid", "OfferQuest" ).addKey( "quest", name ).addInteger( "money", key._money ).str();
        }

        static const Row& getRow( ExtractionRaidOfferType type )
        {
            static constexpr EnumArray<ExtractionRaidOfferType, Row> kArrRow = EnumArray<ExtractionRaidOfferType, Row>::makeKeyed( {
                {  ExtractionRaidOfferType::Buy,     { &OfferOps::fillBuy, &OfferOps::formatBuy }},
                {ExtractionRaidOfferType::Craft, { &OfferOps::fillCraft, &OfferOps::formatCraft }},
                {ExtractionRaidOfferType::Quest, { &OfferOps::fillQuest, &OfferOps::formatQuest }},
            } );
            return kArrRow[type];
        }
    };

    struct ExtractionRaidViewComponent::PhaseOps
    {
        struct Row
        {
            void ( *_fill )( const ExtractionRaidRun& run, HUDKey& inoutKey ); ///< 그 단계의 글을 만드는 값을 모은다
            void ( *_format )( const HUDKey& key, const ExtractionRaidCounter& counter, const ItemCatalog& items, string& outChoice, string& outPrompt );
        };

        static void fillBase( const ExtractionRaidRun& run, HUDKey& inoutKey )
        {
            const ExtractionRaidStash& stash  = run.getStash();
            const InventorySlot* const pPiece = stash.getVaultTab().findFilledSlot( run.getCursor() );
            const bool                 bKnown = pPiece != nullptr && stash.getBag().getCatalog().find( pPiece->_itemID ) != nullptr;
            inoutKey._vaultCount              = stash.countVaultItems();
            inoutKey._money                   = run.computeMoney();
            if ( bKnown )
            {
                inoutKey._selectedItem  = pPiece->_itemID;
                inoutKey._selectedCount = pPiece->_count;
            }
            const ExtractionRaidRun::Offer* const pOffer = run.findSelectedOffer();
            if ( pOffer != nullptr )
            {
                inoutKey._offer = *pOffer;
                OfferOps::getRow( pOffer->_type )._fill( run, *pOffer, inoutKey );
            }
        }

        static void formatBase( const HUDKey& key, const ExtractionRaidCounter& counter, const ItemCatalog& items, string& outChoice, string& outPrompt )
        {
            const ItemDef* const pDef = key._selectedItem.empty() ? nullptr : items.find( key._selectedItem );
            if ( key._offer._id.empty() == false )
                outChoice = OfferOps::getRow( key._offer._type )._format( key, counter, items );
            else if ( pDef != nullptr ) // 아이템 이름은 현지화 표의 원문이다(`*.items.xml` 의 name)
                outChoice = SW_LOCALIZED_MESSAGE( "ExtractionRaid", "StashSelected" ).addInteger( "count", key._vaultCount ).addKey( "item", pDef->_name ).addInteger( "amount", key._selectedCount ).str();
            else
                outChoice = SW_LOCALIZED_MESSAGE( "ExtractionRaid", "Stash" ).addInteger( "count", key._vaultCount ).str();
            outPrompt = SW_LOCKEYREF( "ExtractionRaid", "BasePrompt" );
        }

        static void fillRaid( const ExtractionRaidRun& run, HUDKey& inoutKey )
        {
            const ItemDef* const pAmmo = run.findLoadedAmmo();
            inoutKey._raidSeconds      = static_cast<int32>( run.getRaidTimeLeft() );
            inoutKey._roundCount       = pAmmo != nullptr ? run.getStash().getBag().getItemCount( pAmmo->_id ) : 0;
            inoutKey._visibleCount     = run.countVisibleBots();
            inoutKey._bExtractHold     = run.getExtractTimeLeft() > 0.0f;
            inoutKey._bBetterGear      = run.findBetterGearSlot().has_value();
        }

        static void formatRaid( const HUDKey& key, const ExtractionRaidCounter&, const ItemCatalog&, string& outChoice, string& outPrompt )
        {
            outChoice = SW_LOCALIZED_MESSAGE( "ExtractionRaid", "Raid" ).addInteger( "time", key._raidSeconds ).addInteger( "rounds", key._roundCount ).addInteger( "visible", key._visibleCount ).str();
            if ( key._bExtractHold )
                outPrompt = SW_LOCKEYREF( "ExtractionRaid", "Extracting" );
            else if ( key._bBetterGear ) // 주운 장비는 껴야 쓴다
                outPrompt = SW_LOCKEYREF( "ExtractionRaid", "EquipPrompt" );
        }

        static void fillSettled( const ExtractionRaidRun& run, HUDKey& inoutKey )
        {
            inoutKey._result    = run.getResult();
            inoutKey._keptCount = run.getSettlement()._keptCount;
            inoutKey._lostCount = run.getSettlement()._lostCount;
        }

        static void formatSettled( const HUDKey& key, const ExtractionRaidCounter&, const ItemCatalog&, string& outChoice, string& outPrompt )
        {
            outChoice = SW_LOCALIZED_MESSAGE( "ExtractionRaid", "Settled" ).addInteger( "kept", key._keptCount ).addInteger( "lost", key._lostCount ).str();
            outPrompt = key._result == ExtractionRaidResult::Extracted ? SW_LOCKEYREF( "ExtractionRaid", "Extracted" ) : SW_LOCKEYREF( "ExtractionRaid", "Lost" );
        }

        static const Row& getRow( ExtractionRaidPhase phase )
        {
            static constexpr EnumArray<ExtractionRaidPhase, Row> kArrRow = EnumArray<ExtractionRaidPhase, Row>::makeKeyed( {
                {   ExtractionRaidPhase::Base,       { &PhaseOps::fillBase, &PhaseOps::formatBase }},
                {   ExtractionRaidPhase::Raid,       { &PhaseOps::fillRaid, &PhaseOps::formatRaid }},
                {ExtractionRaidPhase::Settled, { &PhaseOps::fillSettled, &PhaseOps::formatSettled }},
            } );
            return kArrRow[phase];
        }
    };

    ExtractionRaidViewComponent::ExtractionRaidViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&ExtractionRaidViewComponent::updateView, &ExtractionRaidViewComponent::submitInput>() )
        , _fighterViews{ *this }
        , _blockViews{ *this }
        , _hudKey{}
        , _statusLine{}
        , _choiceLine{}
        , _promptLine{}
        , _bHUDCached{ SW_FALSE }
    {
    }

    ExtractionRaidViewComponent::~ExtractionRaidViewComponent() = default;

    void ExtractionRaidViewComponent::updateView( GameObjectManager& manager, ExtractionRaidGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &ExtractionRaidViewComponent::showRaid, manager, director );
        updateHUD( director );
    }

    void ExtractionRaidViewComponent::submitInput( const GameModeInput& input, ExtractionRaidGameModeComponent& director )
    {
        ExtractionRaidCommand command;
        command._move      = input.getVector2D( _moveAction ).clampedToLength( 1.0f );
        command._bFire     = input.wasActionTriggered( _fireAction );
        command._bInteract = input.wasActionTriggered( _interactAction );
        command._bHeal     = input.wasActionTriggered( _healAction );
        command._bStore    = input.wasActionTriggered( _storeAction );
        command._bCursor   = input.wasActionTriggered( _cursorAction );
        command._bEquip    = input.wasActionTriggered( _equipAction );
        command._bSell     = input.wasActionTriggered( _sellAction );
        director.setCommand( command );
    }

    void ExtractionRaidViewComponent::showFlat( GameObjectManager& manager, const float2& center, const float2& size, float32 height, const SRGBColor& color )
    {
        const AbsolutePosition position{
            float3{ center._x, height, center._y }
        };
        (void)_blockViews.show( manager, _blockPrefab, position, float3{ size._x, kFlatHeight, size._y }, 0.0f, color );
    }

    void ExtractionRaidViewComponent::showConeEdge( GameObjectManager& manager, const ExtractionRaidRun& run, float32 range, float32 angle )
    {
        const float2& facing = run.getFacing();
        const float32 cosine = MathUtil::cos( angle );
        const float32 sine   = MathUtil::sin( angle );
        const float2  edge{ facing._x * cosine - facing._y * sine, facing._x * sine + facing._y * cosine };
        const int32   markerCount = static_cast<int32>( MathUtil::floor( range / kConeSpacing ) );
        for ( int32 marker = 1; marker <= markerCount; ++marker )
        {
            const float32 distance = static_cast<float32>( marker ) * kConeSpacing;
            showFlat( manager, run.getPosition() + edge * distance, float2{ kMarkerSize, kMarkerSize }, kFlatHeight * 2.0f, _coneColor );
        }
    }

    void ExtractionRaidViewComponent::showRaid( GameObjectManager& manager, const ExtractionRaidGameModeComponent& director )
    {
        const ExtractionRaidRun&     run     = director.getRun();
        const ExtractionRaidCatalog& catalog = *director.findCatalog(); // 열린 판은 카탈로그를 쥐고 있다
        const ExtractionRaidRules&   rules   = catalog.getRules();
        const auto                   place   = []( const float2& point, float32 height )
        {
            return AbsolutePosition{
                float3{ point._x, height, point._y }
            };
        };
        showFlat( manager, _groundCenter, _groundSize, -kFlatHeight, _groundColor );
        const ExtractionRaidBaseDef& base = catalog.getBase();
        showFlat( manager, float2{ base._x, base._z }, float2{ base._radius * 2.0f, base._radius * 2.0f }, 0.0f, _baseColor );
        for ( const ExtractionRaidExitDef& exit : catalog.getExits() )
        {
            showFlat( manager, float2{ exit._x, exit._z }, float2{ exit._radius * 2.0f, exit._radius * 2.0f }, 0.0f, _exitColor );
        }
        for ( const ExtractionRaidWallDef& wall : catalog.getWallDefs() )
        {
            _blockViews.showStanding( manager, _blockPrefab, place( float2{ wall._x, wall._z }, 0.0f ), float3{ wall._sizeX, kWallHeight, wall._sizeZ }, _wallColor );
        }
        for ( size_t index = 0; index < catalog.getCrateDefs().size(); ++index )
        {
            const ExtractionRaidCrateDef& crate = catalog.getCrateDefs()[index];
            if ( run.getCrateLeft( index ) > 0 )
                _blockViews.showStanding( manager, _blockPrefab, place( float2{ crate._x, crate._z }, 0.0f ), float3{ kCrateSize, kCrateSize, kCrateSize }, _crateColor );
        }
        for ( size_t index = 0; index < run.getBots().size(); ++index )
        {
            const ExtractionRaidBotState& bot = run.getBots()[index];
            if ( bot._body._health.isAlive() == false )
            {
                if ( bot._lootLeft > 0 )
                    showFlat( manager, bot._position, float2{ kCrateSize, kCrateSize }, kFlatHeight, _fallenColor );
                continue;
            }
            // 시야 밖이거나 벽에 가린 산 봇은 보이지 않는다.
            if ( run.isBotVisible( index ) )
                (void)_fighterViews.show( manager, _fighterPrefab, place( bot._position, 0.0f ), float3{ 1.0f, 1.0f, 1.0f }, OrientationUtil::computeYaw( float3::fromHorizontal( bot._facing ) ), bot._bAlerted ? _alertedColor : _botColor );
        }
        (void)_fighterViews.show( manager, _fighterPrefab, place( run.getPosition(), 0.0f ), float3{ 1.0f, 1.0f, 1.0f }, OrientationUtil::computeYaw( float3::fromHorizontal( run.getFacing() ) ), _playerColor );
        showConeEdge( manager, run, rules._visionRange, rules._visionHalfAngle.radians() );
        showConeEdge( manager, run, rules._visionRange, -rules._visionHalfAngle.radians() );
    }

    ExtractionRaidViewComponent::HUDKey ExtractionRaidViewComponent::makeHUDKey( const ExtractionRaidRun& run ) const
    {
        const ExtractionRaidStash& stash = run.getStash();
        HUDKey                     key;
        key._phase      = run.getPhase();
        key._health     = static_cast<int32>( run.getPlayer()._health.getHealth() );
        key._bleedCount = run.getPlayer()._bleedCount;
        key._armorTier  = run.computeArmorTier();
        key._bagCount   = stash.countBagItems();
        PhaseOps::getRow( key._phase )._fill( run, key );
        return key;
    }

    void ExtractionRaidViewComponent::formatHUD( const HUDKey& key, const ExtractionRaidCounter& counter, const ItemCatalog& items )
    {
        LocalizedMessage status = SW_LOCALIZED_MESSAGE( "ExtractionRaid", "Status" );
        status.addInteger( "health", key._health ).addInteger( "bleed", key._bleedCount ).addInteger( "armor", key._armorTier ).addInteger( "bag", key._bagCount );
        string choice;
        string prompt;
        PhaseOps::getRow( key._phase )._format( key, counter, items, choice, prompt );
        // 풀지 않은 메시지를 그대로 넣는다 — 공용 HUD 문서 `run_hud` 의 글 위젯이 그릴 때 풀어, 언어를 바꾸면 다음 갱신을 기다리지 않고 따라 바뀐다.
        _statusLine = status.str();
        _choiceLine = std::move( choice );
        _promptLine = std::move( prompt );
    }

    void ExtractionRaidViewComponent::updateHUD( const ExtractionRaidGameModeComponent& director )
    {
        const ExtractionRaidRun& run = director.getRun();
        const HUDKey             key = makeHUDKey( run );
        if ( _bHUDCached == SW_FALSE || ( key == _hudKey ) == false )
        {
            formatHUD( key, run.getCounter(), run.getStash().getBag().getCatalog() );
            _hudKey     = key;
            _bHUDCached = SW_TRUE;
        }
        ensureHUDViewModel<RunHUDViewModel>().setLines( _statusLine, _choiceLine, _promptLine );
    }
} // namespace sw

#include "ExtractionRaidViewComponent.cpp.gen.inl"
