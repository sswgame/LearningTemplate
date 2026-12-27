#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/Component/LaneBattleGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/AreaIndicatorComponent.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class LaneBattleViewComponent
     * @brief 공격로 대전의 클라이언트 몫 — 입력 맵 액션을 플레이어 명령으로 바꾸고, 씬의 표지 오브젝트를 챔피언 · 건물 · 그 밖의 유닛 자리에 놓고, 겨눔 범위와 HUD 를 보입니다.
     * @details 겨눔은 마우스가 가리키는 땅이다(카메라가 없으면 가장 가까운 보이는 적). 대상 겨눔은 그 지점에서 가장 가까운 보이는 적이다.
     *          어빌리티 키를 누르고 있으면 범위를 보이고 떼면 쓴다(LoL 의 표시 뒤 빠른 시전). 밴픽에서는 Q 가 남은 첫 챔피언을 금지하거나 고르고, W 가 내 자리와 다음 자리를 바꾼다.
     *          상점 화면(상점 액션)이 열려 있으면 Q 가 다음 아이템, W 가 사기, E 가 팔기이고 어빌리티는 쓰지 않는다(LoL 의 상점 화면 · 추천 아이템).
     *          shortcut: 게임패드 겨눔은 없다(마우스 자리를 읽는다). 패드 조작을 다듬을 때 오른쪽 스틱 겨눔을 더한다.
     */
    REFLECT( Category = "LaneBattle", DisplayName = "Lane Battle View", Tooltip = "Client side of a lane battle: aims and sends input commands to the Lane Battle Game Mode, places unit markers, draws the range preview and the HUD" )
    class LaneBattleViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit LaneBattleViewComponent( GameObject& owner );
        ~LaneBattleViewComponent() override = default;

        FUNCTION( Watch = "LaneBattle.AimSlot", Tooltip = "Cast slot held for the range preview, -1 while none is held" )
        int32 getAimSlot() const { return _aimSlot; }
        FUNCTION( Watch = "LaneBattle.CursorAim", Tooltip = "1 while the aim comes from the pointer" )
        int32 getCursorAim() const { return _bCursorAim; }
        FUNCTION( Watch = "LaneBattle.Preview", Tooltip = "1 while the range preview is drawn on the preview object" )
        int32 getPreviewShown() const { return _bPreviewShown; }
        FUNCTION( Watch = "LaneBattle.HUD", Tooltip = "1 once the HUD lines are written" )
        int32 getHUDShown() const { return hasHUDViewModel() ? 1 : 0; }
        FUNCTION( Watch = "LaneBattle.ShopOpen", Tooltip = "1 while the shop screen is open" )
        int32 getShopOpen() const { return _bShopOpen; }
        FUNCTION( Watch = "LaneBattle.ShopItem", Tooltip = "Catalog index of the item selected on the shop screen" )
        int32 getShopItem() const { return _shopItem; }

    private:
        void updateView( GameObjectManager& manager, LaneBattleGameModeComponent& director );
        void submitInput( const GameModeInput& input, LaneBattleGameModeComponent& director );
        void submitDraftInput( const GameModeInput& input, LaneBattleGameModeComponent& director ) const;
        void submitShopInput( const GameModeInput& input, LaneBattleGameModeComponent& director );
        /** @brief 상점 화면의 두 줄(아이템 목록, 선택한 아이템의 값 · 재료)을 씁니다. 추천은 살 수 있는 것 중 가장 비싼, 아직 없는 아이템입니다. */
        void                             writeShopLines( const LaneBattleMatch& match, int32 player, string& outList, string& outDetail ) const;
        void                             placeMarkers( GameObjectManager& manager, const LaneBattleMatch& match, int32 team );
        void                             placePreview( GameObjectManager& manager, const LaneBattleMatch& match, int32 player );
        void                             updateHUD( const LaneBattleMatch& match, int32 player );
        const AssetRef<MeshAssetFormat>& findUnitMesh( LaneUnitType type ) const;
        /** @brief 어빌리티 칸 @p slot(0 ~ `LaneBattleMatch::kCastWard`)을 쓰는 입력 액션입니다. 입력 읽기와 HUD 의 키 표기가 이 한 표를 쓴다. */
        const hashed_string& getCastAction( int32 slot ) const;

        static bool submitCommand( LaneBattleGameModeComponent& director, LaneCommandType type, int32 slot, int32 value, const float2& point, const hashed_string& id );
        /** @brief @p point 에 가장 가까운, @p team 이 보는 적입니다. @p origin 에서 겨눔 거리 밖은 보지 않습니다. */
        static int32 findAimTarget( const LaneBattleMatch& match, int32 team, const float2& origin, const float2& point );

    private:
        static constexpr float32 kHiddenHeight   = -10.0f; ///< 남는 표지를 두는 바닥 아래 높이
        static constexpr float32 kChampionHeight = 1.0f;
        static constexpr float32 kChampionWidth  = 1.2f;
        static constexpr float32 kChampionTall   = 2.0f;
        static constexpr float32 kBuildingWidth  = 2.0f;
        static constexpr float32 kBuildingTall   = 3.0f;
        static constexpr float32 kUnitWidth      = 0.6f;
        static constexpr float32 kUnitTall       = 0.8f;
        static constexpr float32 kHiddenSize     = 0.1f;
        static constexpr float32 kMoveLead       = 3.0f;  ///< 이동 입력 방향 앞에 목적지를 둘 거리(m)
        static constexpr float32 kAimRange       = 20.0f; ///< 이 안의 보이는 적을 겨눈다(m)
        static constexpr float32 kAimForward     = 4.0f;  ///< 겨눌 것이 없을 때 겨누는 앞쪽 거리(m)
        static constexpr float32 kPreviewHeight  = 0.05f;
        static constexpr float32 kPreviewPoint   = 1.0f; ///< 피해 범위가 없는 지점 · 자기 어빌리티의 표시 반지름(m)
        static constexpr int32   kNoSlot         = -1;

        PROPERTY( Category = "Input", DisplayName = "Move Action" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Cast Q Action" )
        hashed_string _qAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Cast W Action" )
        hashed_string _wAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Cast E Action" )
        hashed_string _eAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Cast R Action" )
        hashed_string _rAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Spell Action" )
        hashed_string _spellAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Ward Action" )
        hashed_string _wardAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Recall Action" )
        hashed_string _recallAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Buy Action", Tooltip = "Buys the first item the champion can afford" )
        hashed_string _buyAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Guard Action", Tooltip = "Raises the guard; the match judges guard and parry" )
        hashed_string _guardAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Shop Action", Tooltip = "Opens and closes the shop screen" )
        hashed_string _shopAction{};
        PROPERTY( Category = "Scene", DisplayName = "Champion Markers", Tooltip = "Objects shown as the champions, in champion order" )
        vector<GameObjectHandle> _listChampionMarker{};
        PROPERTY( Category = "Scene", DisplayName = "Unit Markers", Tooltip = "Objects shown as the other living units; units beyond the count are not shown" )
        vector<GameObjectHandle> _listUnitMarker{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Minion Mesh", Tooltip = "Unit-box mesh a unit marker takes for a minion" )
        AssetRef<MeshAssetFormat> _minionMesh{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Turret Mesh", Tooltip = "Unit-box mesh a unit marker takes for a turret" )
        AssetRef<MeshAssetFormat> _turretMesh{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Nexus Mesh", Tooltip = "Unit-box mesh a unit marker takes for a nexus" )
        AssetRef<MeshAssetFormat> _nexusMesh{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Monster Mesh", Tooltip = "Unit-box mesh a unit marker takes for a jungle monster" )
        AssetRef<MeshAssetFormat> _monsterMesh{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Ward Mesh", Tooltip = "Unit-box mesh a unit marker takes for a ward" )
        AssetRef<MeshAssetFormat> _wardMesh{};
        PROPERTY( Category = "Scene", DisplayName = "Camera", Tooltip = "Fixed camera the pointer aim is read through" )
        GameObjectHandle _cameraObject{};
        PROPERTY( Category = "Scene", DisplayName = "Range Preview", Tooltip = "Object with an Area Indicator that shows the range of the held ability" )
        GameObjectHandle _previewObject{};

        PROPERTY( Transient )
        float2 _aimPoint{}; ///< 마지막 입력의 겨눔 지점(판 좌표)
        PROPERTY( Transient )
        int32 _aimSlot{ kNoSlot };
        PROPERTY( Transient )
        int32 _bCursorAim{ 0 };
        PROPERTY( Transient )
        int32 _bPreviewShown{ 0 };
        PROPERTY( Transient )
        int32 _bShopOpen{ 0 };
        PROPERTY( Transient )
        int32 _shopItem{ 0 };
    };

    LaneBattleViewComponent::LaneBattleViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&LaneBattleViewComponent::updateView, &LaneBattleViewComponent::submitInput>() )
    {
    }

    void LaneBattleViewComponent::updateView( GameObjectManager& manager, LaneBattleGameModeComponent& director )
    {
        dispatchInput( manager, director );
        const LaneBattleMatch& match = director.getMatch();
        if ( match.getCatalog() == nullptr || match.getChampions().empty() )
            return;
        const int32 player = director.getLocalPlayer();
        placeMarkers( manager, match, match.getChampions()[static_cast<size_t>( player )]._team );
        placePreview( manager, match, player );
        updateHUD( match, player );
    }

    const AssetRef<MeshAssetFormat>& LaneBattleViewComponent::findUnitMesh( LaneUnitType type ) const
    {
        switch ( type )
        {
            case LaneUnitType::Champion: // 챔피언 표지는 씬의 캐릭터다. 유닛 표지에는 오지 않는다
            case LaneUnitType::Minion:
                return _minionMesh;
            case LaneUnitType::Turret:
                return _turretMesh;
            case LaneUnitType::Nexus:
                return _nexusMesh;
            case LaneUnitType::Monster:
                return _monsterMesh;
            case LaneUnitType::Ward:
                return _wardMesh;
        }
        return _minionMesh;
    }

    void LaneBattleViewComponent::placeMarkers( GameObjectManager& manager, const LaneBattleMatch& match, int32 team )
    {
        size_t champion = 0;
        for ( const LaneChampion& entry : match.getChampions() )
        {
            if ( champion >= _listChampionMarker.size() || entry._unit == kNoLaneIndex )
                break;
            const LaneUnit& unit   = match.getUnits()[static_cast<size_t>( entry._unit )];
            const bool      bShown = unit.isAlive() && match.isVisible( team, entry._unit );
            const float32   height = bShown ? kChampionHeight : kHiddenHeight;
            placeRoot( manager, _listChampionMarker[champion++], AbsolutePosition::fromGround( unit._position, height ), float3( kChampionWidth, kChampionTall, kChampionWidth ) );
        }
        size_t marker = 0;
        for ( int32 index = 0; index < static_cast<int32>( match.getUnits().size() ); ++index )
        {
            if ( marker >= _listUnitMarker.size() )
                break;
            const LaneUnit& unit   = match.getUnits()[static_cast<size_t>( index )];
            const bool      bOther = unit.isAlive() && unit._type != LaneUnitType::Champion;
            if ( bOther == false || match.isVisible( team, index ) == false )
                continue;
            const bool    bBuilding = unit._type == LaneUnitType::Turret || unit._type == LaneUnitType::Nexus;
            const float32 height    = bBuilding ? kBuildingTall : kUnitTall;
            const float32 width     = bBuilding ? kBuildingWidth : kUnitWidth;
            // 표지 하나를 종류가 섞인 유닛이 돌려 쓰므로 자리를 줄 때 메시를 맞춘다.
            const GameObjectHandle& handle  = _listUnitMarker[marker++];
            GameObject* const       pObject = handle.isValid() ? manager.resolveGameObject( handle ) : nullptr;
            MeshComponent* const    pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
            const string&           mesh    = findUnitMesh( unit._type ).path();
            if ( pMesh != nullptr && pMesh->getMeshID() != mesh )
                pMesh->setMeshID( mesh );
            placeRoot( manager, handle, AbsolutePosition::fromGround( unit._position, height * 0.5f ), float3( width, height, width ) );
        }
        for ( ; marker < _listUnitMarker.size(); ++marker )
        {
            placeRoot( manager, _listUnitMarker[marker], AbsolutePosition::fromGround( float2{}, kHiddenHeight ), float3( kHiddenSize, kHiddenSize, kHiddenSize ) );
        }
    }

    void LaneBattleViewComponent::placePreview( GameObjectManager& manager, const LaneBattleMatch& match, int32 player )
    {
        _bPreviewShown                           = 0;
        GameObject* const             pObject    = _previewObject.isValid() ? manager.resolveGameObject( _previewObject ) : nullptr;
        AreaIndicatorComponent* const pIndicator = pObject != nullptr ? pObject->getComponent<AreaIndicatorComponent>() : nullptr;
        if ( pIndicator == nullptr )
            return;
        const bool                  bPreview = match.getPhase() == LanePhase::Battle && _aimSlot != kNoSlot;
        const LaneAbilityDef* const pAbility = bPreview ? match.findAbility( player, _aimSlot ) : nullptr;
        const int32                 self     = match.getChampions()[static_cast<size_t>( player )]._unit;
        if ( pAbility == nullptr || match.getUnits()[static_cast<size_t>( self )].isAlive() == false )
        {
            pIndicator->hidePreview( manager );
            return;
        }
        const float2      origin    = match.getUnits()[static_cast<size_t>( self )]._position;
        const float2      point     = LaneBattleMatch::clampCastPoint( *pAbility, origin, _aimPoint );
        LaneAreaFootprint footprint = LaneBattleMatch::makeFootprint( *pAbility, origin, point );
        // 대상 겨눔은 사거리를, 피해 범위가 없는 것(이동 · 회복 · 와드)은 닿는 자리를 보인다.
        const bool bUnitAim = pAbility->_aim == LaneAimType::Unit;
        if ( bUnitAim || pAbility->_effect != LaneAbilityEffect::Damage )
        {
            footprint._center        = pAbility->_aim == LaneAimType::Point ? point : origin;
            footprint._shape         = AreaShape{};
            footprint._shape._radius = bUnitAim ? pAbility->_range : kPreviewPoint;
        }
        placeRoot( manager, _previewObject, AbsolutePosition::fromGround( footprint._center, kPreviewHeight ), float3( 1.0f, 1.0f, 1.0f ) );
        SceneComponent* const pRoot = pObject->getPrimarySceneComponent();
        if ( pRoot != nullptr )
            pRoot->setLocalRotation( float3( 0.0f, MathUtil::atan2( footprint._forward._x, footprint._forward._y ), 0.0f ) );
        pIndicator->showPreview( manager, footprint._shape );
        _bPreviewShown = 1;
    }

    const hashed_string& LaneBattleViewComponent::getCastAction( const int32 slot ) const
    {
        const hashed_string* const arrCast[] = { &_qAction, &_wAction, &_eAction, &_rAction, &_spellAction, &_wardAction };
        static_assert( SW_COUNT_OF( arrCast ) == LaneBattleMatch::kCastWard + 1, "어빌리티 칸마다 액션이 하나다" );
        return *arrCast[slot];
    }

    void LaneBattleViewComponent::updateHUD( const LaneBattleMatch& match, int32 player )
    {
        const LaneBattleCatalog& catalog  = *match.getCatalog();
        const LaneChampion&      champion = match.getChampions()[static_cast<size_t>( player )];
        // 글은 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다. 챔피언 · 아이템 · 기술은 데이터의 id 그대로다.
        string status;
        string choice;
        string info;
        if ( match.getPhase() == LanePhase::Draft )
        {
            const DraftState&      draft   = match.getDraft();
            const DraftTurn* const pTurn   = draft.findTurn();
            const int32            seconds = static_cast<int32>( draft.getRemainingSeconds() );
            if ( draft.isPicked() )
                status = SW_LOCALIZED_MESSAGE( "LaneBattle", "DraftSwap" ).addInteger( "seconds", seconds ).str();
            else if ( pTurn != nullptr )
                status = ( pTurn->_bBan ? SW_LOCALIZED_MESSAGE( "LaneBattle", "DraftBan" ) : SW_LOCALIZED_MESSAGE( "LaneBattle", "DraftPick" ) ).addInteger( "team", pTurn->_team ).addInteger( "seconds", seconds ).str();
            else
                status = SW_LOCALIZED_MESSAGE( "LaneBattle", "DraftBlind" ).addInteger( "seconds", seconds ).str();
            StringBuilder<constant::buffer::kMax512> bans;
            for ( const hashed_string& ban : draft.getBans() )
            {
                bans.appendFormat( " %#", ban.c_str() );
            }
            choice = SW_LOCALIZED_MESSAGE( "LaneBattle", "Bans" ).addText( "bans", bans.view() ).str();
            vector<string> listTeam;
            for ( int32 team = 0; team < LaneBattleMatch::kTeamCount; ++team )
            {
                StringBuilder<constant::buffer::kMax512> picks;
                for ( int32 seat = 0; seat < catalog.getRules()._teamSize; ++seat )
                {
                    const hashed_string pick = draft.findPick( champion._team, team, seat );
                    picks.appendFormat( " %#", pick.empty() ? "?" : pick.c_str() );
                }
                listTeam.push_back( SW_LOCALIZED_MESSAGE( "LaneBattle", "TeamPicks" ).addInteger( "team", team ).addText( "picks", picks.view() ).str() );
            }
            info = LocalizedMessage::join( "  ", listTeam );
        }
        else
        {
            const LaneUnit&                          self = match.getUnits()[static_cast<size_t>( champion._unit )];
            StringBuilder<constant::buffer::kMax512> items;
            for ( const ItemStack& item : champion._items.getItems() )
            {
                items.appendFormat( " %#", item._itemID.c_str() );
            }
            status = SW_LOCALIZED_MESSAGE( "LaneBattle", "Status" )
                         .addInteger( "level", champion._progress.getLevel() )
                         .addInteger( "health", static_cast<int32>( self._health ) )
                         .addInteger( "maxHealth", static_cast<int32>( self._maxHealth ) )
                         .addInteger( "gold", static_cast<int32>( champion._gold ) )
                         .addInteger( "kills", champion._kills )
                         .addInteger( "deaths", champion._deaths )
                         .addInteger( "assists", champion._assists )
                         .addText( "items", items.view() )
                         .str();
            if ( _bShopOpen != 0 )
            {
                writeShopLines( match, player, choice, info );
            }
            else
            {
                // 기술: 키 · id · 등급 · 남은 재사용 시간(초). 낱말이 없는 기호 글이다. 키는 글자를 적지 않고 액션 태그로 둔다 — 텍스트 위젯이 입력 맵의 바인딩에서
                // 지금 장치의 표기로 바꾼다(`[action=이름]`, `UIActionGlyphSource`). 키를 다시 묶거나 패드를 쥐면 표기가 따라온다.
                StringBuilder<constant::buffer::kMax512> abilities;
                for ( int32 slot = 0; slot <= LaneBattleMatch::kCastWard; ++slot )
                {
                    const LaneAbilityDef* const pAbility = match.findAbility( player, slot );
                    if ( pAbility == nullptr )
                        continue;
                    abilities.appendFormat( "[action=%#] %#", getCastAction( slot ).c_str(), pAbility->_id.c_str() );
                    if ( slot < LaneChampion::kSkillSlots )
                        abilities.appendFormat( " r%#", champion._rank[slot] );
                    if ( champion._cooldown[slot] > Duration::zero() )
                        abilities.appendFormat( " (%#s)", static_cast<int32>( champion._cooldown[slot].toSecondsFloat32() ) + 1 );
                    abilities.append( "  " );
                }
                choice = abilities.toString();
                vector<string> listInfo;
                // 상점: 아직 없는 첫 아이템과 지금 치를 값(가진 재료만큼 싸다).
                for ( const LaneItemDef& item : catalog.getItems().getAll() )
                {
                    if ( champion._items.hasItem( item._id ) )
                        continue;
                    listInfo.push_back( SW_LOCALIZED_MESSAGE( "LaneBattle", "Buy" ).addText( "item", item._id.c_str() ).addInteger( "price", match.computePrice( player, item._id ) ).str() );
                    break;
                }
                // 지도: 팀마다 남은 포탑과 본진 체력.
                for ( int32 team = 0; team < LaneBattleMatch::kTeamCount; ++team )
                {
                    int32 turretCount = 0;
                    int32 nexus       = 0;
                    for ( const LaneUnit& unit : match.getUnits() )
                    {
                        if ( unit._team != team || unit.isAlive() == false )
                            continue;
                        turretCount += unit._type == LaneUnitType::Turret ? 1 : 0;
                        nexus += unit._type == LaneUnitType::Nexus ? static_cast<int32>( unit._health ) : 0;
                    }
                    listInfo.push_back( SW_LOCALIZED_MESSAGE( "LaneBattle", "TeamStatus" ).addInteger( "team", team ).addInteger( "turrets", turretCount ).addInteger( "nexus", nexus ).str() );
                }
                info = LocalizedMessage::join( "  ", listInfo );
            }
        }
        ensureHUDViewModel<RunHUDViewModel>().setLines( status, choice, info );
    }

    void LaneBattleViewComponent::writeShopLines( const LaneBattleMatch& match, int32 player, string& outList, string& outDetail ) const
    {
        const vector<LaneItemDef>& listItem     = match.getCatalog()->getItems().getAll();
        const LaneChampion&        champion     = match.getChampions()[static_cast<size_t>( player )];
        const LaneItemDef*         pRecommended = nullptr;
        for ( const LaneItemDef& item : listItem )
        {
            const bool bOwned      = champion._items.hasItem( item._id );
            const bool bAffordable = static_cast<float32>( match.computePrice( player, item._id ) ) <= champion._gold;
            if ( bOwned || bAffordable == false )
                continue;
            if ( pRecommended == nullptr || item._cost > pRecommended->_cost )
                pRecommended = &item;
        }
        StringBuilder<constant::buffer::kMax512> items;
        for ( int32 index = 0; index < static_cast<int32>( listItem.size() ); ++index )
        {
            const LaneItemDef& item = listItem[static_cast<size_t>( index )];
            items.appendFormat( " %#%# %#g", index == _shopItem ? ">" : "", item._id.c_str(), match.computePrice( player, item._id ) );
        }
        outList = SW_LOCALIZED_MESSAGE( "LaneBattle", "Shop" ).addText( "recommended", pRecommended != nullptr ? pRecommended->_id.c_str() : "-" ).addText( "items", items.view() ).str();
        if ( _shopItem >= static_cast<int32>( listItem.size() ) )
            return;
        const LaneItemDef& selected = listItem[static_cast<size_t>( _shopItem )];
        vector<string>     listDetail;
        listDetail.push_back( SW_LOCALIZED_MESSAGE( "LaneBattle", "ShopDetail" )
                                  .addText( "item", selected._id.c_str() )
                                  .addInteger( "attack", static_cast<int32>( selected._attack ) )
                                  .addInteger( "health", static_cast<int32>( selected._health ) )
                                  .addKey( "owned", champion._items.hasItem( selected._id ) ? SW_LOCKEYREF( "LaneBattle", "Yes" ) : SW_LOCKEYREF( "LaneBattle", "No" ) )
                                  .str() );
        for ( const hashed_string& part : { selected._from, selected._from2 } )
        {
            if ( part.empty() == false )
                listDetail.push_back( SW_LOCALIZED_MESSAGE( "LaneBattle", "ShopPart" ).addText( "item", part.c_str() ).str() );
        }
        outDetail = LocalizedMessage::join( "  ", listDetail );
    }

    void LaneBattleViewComponent::submitShopInput( const GameModeInput& input, LaneBattleGameModeComponent& director )
    {
        const vector<LaneItemDef>& listItem = director.getMatch().getCatalog()->getItems().getAll();
        const int32                count    = static_cast<int32>( listItem.size() );
        if ( count == 0 )
            return;
        if ( input.wasActionTriggered( _qAction ) )
            _shopItem = ( _shopItem + 1 ) % count;
        const hashed_string id = listItem[static_cast<size_t>( _shopItem % count )]._id;
        if ( input.wasActionTriggered( _wAction ) )
            (void)submitCommand( director, LaneCommandType::Buy, 0, 0, float2{}, id ); // 값 · 자리는 판이 거절한다
        if ( input.wasActionTriggered( _eAction ) )
            (void)submitCommand( director, LaneCommandType::Sell, 0, 0, float2{}, id );
    }

    bool LaneBattleViewComponent::submitCommand( LaneBattleGameModeComponent& director, LaneCommandType type, int32 slot, int32 value, const float2& point, const hashed_string& id )
    {
        LaneCommand command;
        command._type  = type;
        command._slot  = slot;
        command._value = value;
        command._point = point;
        command._id    = id;
        return director.submitPlayerCommand( command );
    }

    void LaneBattleViewComponent::submitDraftInput( const GameModeInput& input, LaneBattleGameModeComponent& director ) const
    {
        const LaneBattleMatch& match = director.getMatch();
        if ( input.wasActionTriggered( _qAction ) )
        {
            // 판이 거절하는 것(차례 아님 · 이미 고름)은 false 다. 남은 첫 성공에서 멈춘다.
            for ( const LaneChampionDef& choice : match.getCatalog()->getChampions().getAll() )
            {
                if ( submitCommand( director, LaneCommandType::Draft, 0, 0, float2{}, choice._id ) )
                    break;
            }
        }
        if ( input.wasActionTriggered( _wAction ) )
        {
            const int32 teamSize = match.getCatalog()->getRules()._teamSize;
            const int32 seat     = director.getLocalPlayer() % teamSize;
            (void)submitCommand( director, LaneCommandType::DraftSwap, seat, ( seat + 1 ) % teamSize, float2{}, hashed_string{} );
        }
    }

    int32 LaneBattleViewComponent::findAimTarget( const LaneBattleMatch& match, int32 team, const float2& origin, const float2& point )
    {
        int32   target = kNoLaneIndex;
        float32 best   = MathUtil::kMaxFloat;
        for ( int32 index = 0; index < static_cast<int32>( match.getUnits().size() ); ++index )
        {
            const LaneUnit& unit    = match.getUnits()[static_cast<size_t>( index )];
            const bool      bReach  = float2::getDistanceSquared( origin, unit._position ) <= kAimRange * kAimRange;
            const bool      bEnemy  = unit.isAlive() && unit._team != team;
            const bool      bTarget = bEnemy && bReach;
            if ( bTarget == false || match.isVisible( team, index ) == false )
                continue;
            const float32 distance = float2::getDistanceSquared( point, unit._position );
            if ( distance >= best )
                continue;
            target = index;
            best   = distance;
        }
        return target;
    }

    void LaneBattleViewComponent::submitInput( const GameModeInput& input, LaneBattleGameModeComponent& director )
    {
        const LaneBattleMatch& match = director.getMatch();
        if ( match.getCatalog() == nullptr )
            return;
        if ( match.getPhase() == LanePhase::Draft )
        {
            _aimSlot = kNoSlot;
            submitDraftInput( input, director );
            return;
        }
        if ( input.wasActionTriggered( _shopAction ) )
            _bShopOpen = _bShopOpen == 0 ? 1 : 0;
        const int32         player   = director.getLocalPlayer();
        const LaneChampion& champion = match.getChampions()[static_cast<size_t>( player )];
        const LaneUnit&     self     = match.getUnits()[static_cast<size_t>( champion._unit )];
        const float2        move     = input.getVector2D( _moveAction );
        if ( move._x != 0.0f || move._y != 0.0f )
        {
            const float2 goal{ self._position._x + move._x * kMoveLead, self._position._y + move._y * kMoveLead };
            (void)submitCommand( director, LaneCommandType::Move, 0, 0, goal, hashed_string{} );
        }

        if ( input.wasActionTriggered( _guardAction ) )
            (void)submitCommand( director, LaneCommandType::Guard, 0, 0, float2{}, hashed_string{} );
        if ( _bShopOpen != 0 )
        {
            _aimSlot = kNoSlot; // 상점이 열린 동안 Q · W · E 는 상점의 것이다
            submitShopInput( input, director );
            return;
        }

        GameObject* const            pCameraObject = _cameraObject.isValid() ? input.getManager().resolveGameObject( _cameraObject ) : nullptr;
        const CameraComponent* const pCamera       = pCameraObject != nullptr ? pCameraObject->getComponent<CameraComponent>() : nullptr;
        float3                       cursor{};
        _bCursorAim  = pCamera != nullptr && input.tryGetCursorPoint( *pCamera, cursor ) ? 1 : 0;
        int32 target = kNoLaneIndex;
        if ( _bCursorAim != 0 )
        {
            _aimPoint = float2{ cursor._x, cursor._z }; // 판 좌표 x · y 가 씬의 x · z 다
            target    = findAimTarget( match, champion._team, self._position, _aimPoint );
        }
        else
        {
            target    = findAimTarget( match, champion._team, self._position, self._position );
            _aimPoint = target != kNoLaneIndex ? match.getUnits()[static_cast<size_t>( target )]._position : float2{ self._position._x, self._position._y + kAimForward };
        }

        int32 held = kNoSlot;
        for ( int32 slot = 0; slot <= LaneBattleMatch::kCastWard; ++slot )
        {
            if ( input.isActionDown( getCastAction( slot ) ) && held == kNoSlot )
                held = slot;
        }
        const int32 released = held == kNoSlot ? _aimSlot : kNoSlot;
        _aimSlot             = held;
        if ( released != kNoSlot )
        {
            if ( released < LaneChampion::kSkillSlots )
                (void)submitCommand( director, LaneCommandType::LearnSkill, released, 0, float2{}, hashed_string{} );
            const LaneAbilityDef* const pAbility = match.findAbility( player, released );
            if ( pAbility != nullptr )
            {
                const float2 point = LaneBattleMatch::clampCastPoint( *pAbility, self._position, _aimPoint );
                (void)submitCommand( director, LaneCommandType::Cast, released, target, point, hashed_string{} );
            }
        }
        if ( input.wasActionTriggered( _recallAction ) )
            (void)submitCommand( director, LaneCommandType::Recall, 0, 0, float2{}, hashed_string{} );
        if ( input.wasActionTriggered( _buyAction ) )
        {
            for ( const LaneItemDef& item : match.getCatalog()->getItems().getAll() )
            {
                if ( submitCommand( director, LaneCommandType::Buy, 0, 0, float2{}, item._id ) )
                    break;
            }
        }
    }
} // namespace sw

#include "LaneBattleViewComponent.cpp.gen.inl"
