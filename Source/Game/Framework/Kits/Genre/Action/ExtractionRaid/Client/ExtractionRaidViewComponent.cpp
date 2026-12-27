#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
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
#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/Component/ExtractionRaidGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ExtractionRaidViewComponent
     * @brief 출격 · 탈출 판의 클라이언트 쪽입니다. 입력을 디렉터에 내고 땅 · 기지 · 탈출구 · 벽 · 상자 · 플레이어와 시야 원뿔의 가장자리, 시야 안의 봇, 전리품이 남은 주검을 보입니다.
     * @details 시야 밖이거나 벽에 가린 산 봇은 그리지 않는다(규칙이 겨눌 수 없는 것과 같은 판정 `ExtractionRaidRun::isBotVisible`). 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둡니다.
     *          HUD 글은 현지화 메시지(`ExtractionRaid.*`, 엔진 표)다. 공용 HUD 문서 `run_hud` 의 글 위젯은 키를 풀지 않아(`_bLocalized="false"`, 다른 키트가 데이터 글을 그대로 넣는다) 여기서 지금 언어로 풀어 넣는다.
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

    protected:
        void destroyViews( GameObjectManager& manager ) override;

    private:
        void updateView( GameObjectManager& manager, ExtractionRaidGameModeComponent& director );
        void submitInput( const GameModeInput& input, ExtractionRaidGameModeComponent& director );
        void showRaid( GameObjectManager& manager, const ExtractionRaidGameModeComponent& director );
        void showFlat( GameObjectManager& manager, const float2& center, const float2& size, float32 height, const SRGBColor& color );
        void showConeEdge( GameObjectManager& manager, const ExtractionRaidRun& run, float32 range, float32 angle );
        void updateHUD( const ExtractionRaidGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Fire Action" )
        hashed_string _fireAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Interact Action", Tooltip = "Base: take the selected stash slot. Raid: loot the crate or the fallen bot in reach" )
        hashed_string _interactAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Heal Action" )
        hashed_string _healAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Store Action", Tooltip = "Base: put the last bag slot back into the stash" )
        hashed_string _storeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Cursor Action", Tooltip = "Base: select the next filled stash slot" )
        hashed_string _cursorAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Equip Action", Tooltip = "Wear the best armor in the bag, or take the worn armor off when the bag holds none better" )
        hashed_string _equipAction{};
        PROPERTY( Category = "View", DisplayName = "Fighter Prefab", Required )
        AssetRef<PrefabAsset> _fighterPrefab{};
        PROPERTY( Category = "View", DisplayName = "Block Prefab", Required )
        AssetRef<PrefabAsset> _blockPrefab{};
        PROPERTY( Category = "View", DisplayName = "Ground Center", Units = m )
        float2 _groundCenter{ 0.0f, 0.0f };
        PROPERTY( Category = "View", DisplayName = "Ground Size", Units = m )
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

        PROPERTY( Transient )
        PrefabViewPool _fighterViews;
        PROPERTY( Transient )
        PrefabViewPool _blockViews;
    };

    ExtractionRaidViewComponent::ExtractionRaidViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&ExtractionRaidViewComponent::updateView, &ExtractionRaidViewComponent::submitInput>() )
        , _fighterViews{}
        , _blockViews{}
    {
    }

    ExtractionRaidViewComponent::~ExtractionRaidViewComponent() = default;

    void ExtractionRaidViewComponent::destroyViews( GameObjectManager& manager )
    {
        _fighterViews.destroyAll( manager );
        _blockViews.destroyAll( manager );
    }

    void ExtractionRaidViewComponent::updateView( GameObjectManager& manager, ExtractionRaidGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( std::tie( _fighterViews, _blockViews ), manager, &ExtractionRaidViewComponent::showRaid, manager, director );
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
                (void)_fighterViews.show( manager, _fighterPrefab, place( bot._position, 0.0f ), float3{ 1.0f, 1.0f, 1.0f }, MathUtil::atan2( bot._facing._x, bot._facing._y ), bot._bAlerted ? _alertedColor : _botColor );
        }
        (void)_fighterViews.show( manager, _fighterPrefab, place( run.getPosition(), 0.0f ), float3{ 1.0f, 1.0f, 1.0f }, MathUtil::atan2( run.getFacing()._x, run.getFacing()._y ), _playerColor );
        showConeEdge( manager, run, rules._visionRange, rules._visionHalfAngle.radians() );
        showConeEdge( manager, run, rules._visionRange, -rules._visionHalfAngle.radians() );
    }

    void ExtractionRaidViewComponent::updateHUD( const ExtractionRaidGameModeComponent& director )
    {
        const ExtractionRaidRun&   run    = director.getRun();
        const ExtractionRaidStash& stash  = run.getStash();
        const ItemCatalog&         items  = stash.getBag().getCatalog();
        RunHUDViewModel&           hud    = ensureHUDViewModel<RunHUDViewModel>();
        LocalizedMessage           status = SW_LOCALIZED_MESSAGE( "ExtractionRaid", "Status" );
        status.addInteger( "health", static_cast<int32>( run.getPlayer()._health.getHealth() ) ).addInteger( "bleed", run.getPlayer()._bleedCount );
        status.addInteger( "armor", run.computeArmorTier() ).addInteger( "bag", stash.countBagItems() );
        string choice;
        string prompt;
        switch ( run.getPhase() )
        {
            case ExtractionRaidPhase::Base:
            {
                const InventorySlot* pPiece = stash.getVaultTab().findFilledSlot( run.getCursor() );
                const ItemDef*       pDef   = pPiece != nullptr ? items.find( pPiece->_itemID ) : nullptr;
                if ( pDef != nullptr ) // 아이템 이름은 현지화 표의 원문이다(`*.items.xml` 의 name)
                    choice = SW_LOCALIZED_MESSAGE( "ExtractionRaid", "StashSelected" ).addInteger( "count", stash.countVaultItems() ).addKey( "item", pDef->_name ).addInteger( "amount", pPiece->_count ).str();
                else
                    choice = SW_LOCALIZED_MESSAGE( "ExtractionRaid", "Stash" ).addInteger( "count", stash.countVaultItems() ).str();
                prompt = SW_LOCKEYREF( "ExtractionRaid", "BasePrompt" );
                break;
            }
            case ExtractionRaidPhase::Raid:
            {
                const ExtractionRaidAmmoDef* pAmmo  = run.findLoadedAmmo();
                LocalizedMessage             raid   = SW_LOCALIZED_MESSAGE( "ExtractionRaid", "Raid" );
                const int32                  rounds = pAmmo != nullptr ? stash.getBag().getItemCount( pAmmo->_id ) : 0;
                raid.addInteger( "time", static_cast<int32>( run.getRaidTimeLeft() ) ).addInteger( "rounds", rounds ).addInteger( "visible", run.countVisibleBots() );
                choice = raid.str();
                if ( run.getExtractTimeLeft() > 0.0f )
                    prompt = SW_LOCKEYREF( "ExtractionRaid", "Extracting" );
                else if ( run.findBetterArmorSlot().has_value() ) // 주운 방어구는 껴야 막는다
                    prompt = SW_LOCKEYREF( "ExtractionRaid", "EquipPrompt" );
                break;
            }
            case ExtractionRaidPhase::Settled:
            {
                choice = SW_LOCALIZED_MESSAGE( "ExtractionRaid", "Settled" ).addInteger( "kept", run.getSettlement()._keptCount ).addInteger( "lost", run.getSettlement()._lostCount ).str();
                prompt = run.getResult() == ExtractionRaidResult::Extracted ? SW_LOCKEYREF( "ExtractionRaid", "Extracted" ) : SW_LOCKEYREF( "ExtractionRaid", "Lost" );
                break;
            }
        }
        hud.setLines( LocalizedText::resolveNow( status.str() ), LocalizedText::resolveNow( choice ), LocalizedText::resolveNow( prompt ) );
    }
} // namespace sw

#include "ExtractionRaidViewComponent.cpp.gen.inl"
