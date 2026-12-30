#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Action/AreaSurvival/Component/AreaSurvivalGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AreaSurvivalViewComponent
     * @brief 구역 생존의 클라이언트 몫 — 입력 맵 액션을 플레이어 명령으로 바꾸고, 씬의 표지 오브젝트를 생존자 · 야생 동물 자리에 놓습니다.
     * @details 공격은 가장 가까운 적 · 야생, 상호 작용은 손 닿는 상자(없으면 채집), 제작은 지금 만들 수 있는 첫 장비(만들면 장착), 사용은 첫 음식이다.
     *          HUD 세 줄은 상태, 가방 · 지금 만들 수 있는 장비, 지역 지도(금지 `!`, 내 지역 `>`)다.
     */
    REFLECT( Category = "AreaSurvival", DisplayName = "Area Survival View", Tooltip = "Client side of an area survival match: sends input commands to the Area Survival Game Mode on the same object and places marker objects on the units" )
    class AreaSurvivalViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit AreaSurvivalViewComponent( GameObject& owner );
        ~AreaSurvivalViewComponent() override = default;

        FUNCTION( Watch = "AreaSurvival.HUD", Tooltip = "1 once the HUD lines are written" )
        int32 getHUDShown() const { return hasHUDViewModel() ? 1 : 0; }

    private:
        void updateView( GameObjectManager& manager, AreaSurvivalGameModeComponent& director );
        void submitInput( const GameModeInput& input, AreaSurvivalGameModeComponent& director ) const;
        void updateHUD( const AreaSurvivalMatch& match, int32 localPlayer );

    private:
        static constexpr float32 kHiddenHeight   = -10.0f; ///< 죽은 것의 표지를 두는 바닥 아래 높이
        static constexpr float32 kSurvivorHeight = 1.0f;
        static constexpr float32 kWildHeight     = 0.6f;
        static constexpr float32 kWildSize       = 1.2f;
        static constexpr float32 kMoveLead       = 3.0f;  ///< 이동 입력 방향 앞에 목적지를 둘 거리(m)
        static constexpr float32 kAimRange       = 12.0f; ///< 이 안의 가장 가까운 상대를 친다(m)

        PROPERTY( Category = "Input", DisplayName = "Move Action" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Interact Action" )
        hashed_string _interactAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Craft Action" )
        hashed_string _craftAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action" )
        hashed_string _useAction{};
        PROPERTY( Category = "Scene", DisplayName = "Survivor Markers", Tooltip = "Objects shown as the survivors, in survivor order" )
        vector<GameObjectHandle> _listSurvivorMarker{};
        PROPERTY( Category = "Scene", DisplayName = "Wild Markers", Tooltip = "Objects shown as the wild animals, in data order" )
        vector<GameObjectHandle> _listWildMarker{};
    };

    AreaSurvivalViewComponent::AreaSurvivalViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&AreaSurvivalViewComponent::updateView, &AreaSurvivalViewComponent::submitInput>() )
    {
    }

    void AreaSurvivalViewComponent::updateHUD( const AreaSurvivalMatch& match, int32 localPlayer )
    {
        const AreaSurvivalCatalog&         catalog  = *match.getCatalog();
        const AreaSurvivalMatch::Survivor& self     = match.getSurvivors()[static_cast<size_t>( localPlayer )];
        const vector<SurvivalAreaDef>&     listArea = catalog.getAreas().getAll();
        // 글은 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다. 아이템 · 장비 · 지역은 데이터의 id 그대로다.
        vector<string> listStatus;
        listStatus.push_back( SW_LOCALIZED_MESSAGE( "AreaSurvival", "Status" )
                                  .addInteger( "health", static_cast<int32>( self._health ) )
                                  .addInteger( "maxHealth", static_cast<int32>( self._maxHealth ) )
                                  .addInteger( "alive", match.countLiving() )
                                  .addInteger( "closed", match.countRestricted() )
                                  .addInteger( "areas", static_cast<int32>( listArea.size() ) )
                                  .str() );
        const int32 rank = match.getTeamRank( self._team );
        if ( rank > 0 )
            listStatus.push_back( SW_LOCALIZED_MESSAGE( "AreaSurvival", "Rank" ).addInteger( "rank", rank ).str() );
        listStatus.push_back( SW_LOCALIZED_MESSAGE( "AreaSurvival", "Gear" )
                                  .addText( "weapon", self._weapon.empty() ? "-" : self._weapon.c_str() )
                                  .addText( "armor", self._armor.empty() ? "-" : self._armor.c_str() )
                                  .str() );

        StringBuilder<constant::buffer::kMax512> items;
        for ( const ItemStack& item : self._bag.getItems() )
        {
            items.appendFormat( " %#x%#", item._itemID.c_str(), item._count );
        }
        StringBuilder<constant::buffer::kMax512> craft;
        for ( const SurvivalGearDef& gear : catalog.getGear().getAll() )
        {
            ItemStackList crafted = self._bag;
            if ( match.tryCraft( crafted, gear._id ) )
                craft.appendFormat( " %#", gear._id.c_str() );
        }

        const int32                              here = match.findArea( self._position );
        StringBuilder<constant::buffer::kMax512> areas;
        for ( int32 area = 0; area < static_cast<int32>( listArea.size() ); ++area )
        {
            areas.appendFormat( " %#%#%#", area == here ? ">" : "", listArea[static_cast<size_t>( area )]._id.c_str(), match.isAreaRestricted( area ) ? "!" : "" );
        }
        ensureHUDViewModel<RunHUDViewModel>().setLines( LocalizedMessage::join( "  ", listStatus ),
                                                        SW_LOCALIZED_MESSAGE( "AreaSurvival", "Bag" ).addText( "items", items.view() ).addText( "craft", craft.view() ).str(),
                                                        SW_LOCALIZED_MESSAGE( "AreaSurvival", "Map" ).addText( "areas", areas.view() ).str() );
    }

    void AreaSurvivalViewComponent::updateView( GameObjectManager& manager, AreaSurvivalGameModeComponent& director )
    {
        dispatchInput( manager, director );
        const AreaSurvivalMatch& match = director.getMatch();
        if ( match.getCatalog() == nullptr || match.getSurvivors().empty() )
            return;
        updateHUD( match, director.getLocalPlayer() );
        for ( size_t index = 0; index < match.getSurvivors().size() && index < _listSurvivorMarker.size(); ++index )
        {
            const AreaSurvivalMatch::Survivor& survivor = match.getSurvivors()[index];
            const float32                      height   = survivor.isAlive() ? kSurvivorHeight : kHiddenHeight;
            placeRoot( manager, _listSurvivorMarker[index], AbsolutePosition::fromGround( survivor._position, height ), float3( 1.0f, 2.0f, 1.0f ) );
        }
        for ( size_t index = 0; index < match.getWildlife().size() && index < _listWildMarker.size(); ++index )
        {
            const AreaSurvivalMatch::Wildlife& wild   = match.getWildlife()[index];
            const float32                      height = wild.isAlive() ? kWildHeight : kHiddenHeight;
            placeRoot( manager, _listWildMarker[index], AbsolutePosition::fromGround( wild._position, height ), float3( kWildSize, kWildSize, kWildSize ) );
        }
    }

    void AreaSurvivalViewComponent::submitInput( const GameModeInput& input, AreaSurvivalGameModeComponent& director ) const
    {
        const AreaSurvivalMatch&   match    = director.getMatch();
        const AreaSurvivalCatalog* pCatalog = match.getCatalog();
        if ( pCatalog == nullptr )
            return;
        // 판이 거절하는 명령(재료 부족 · 거리 · 쿨다운)은 false 다. 차례로 내 보는 자리는 첫 성공에서 멈춘다.
        const auto send = [&director]( SurvivalCommandType type, int32 value, const float2& point, const hashed_string& id )
        {
            SurvivalCommand command;
            command._type  = type;
            command._value = value;
            command._point = point;
            command._id    = id;
            return director.submitPlayerCommand( command );
        };
        const AreaSurvivalMatch::Survivor& self = match.getSurvivors()[static_cast<size_t>( director.getLocalPlayer() )];
        const float2                       move = input.getVector2D( _moveAction );
        if ( move._x != 0.0f || move._y != 0.0f )
        {
            const float2 goal{ self._position._x + move._x * kMoveLead, self._position._y + move._y * kMoveLead };
            (void)send( SurvivalCommandType::Move, 0, goal, hashed_string{} );
        }

        const auto computeDistanceSquared = [&self]( const float2& point )
        {
            return float2::getDistanceSquared( self._position, point );
        };
        if ( input.wasActionTriggered( _attackAction ) )
        {
            SurvivalCommandType type   = SurvivalCommandType::Attack;
            int32               target = kNoSurvivalIndex;
            float32             best   = kAimRange * kAimRange;
            for ( int32 index = 0; index < static_cast<int32>( match.getSurvivors().size() ); ++index )
            {
                const AreaSurvivalMatch::Survivor& enemy    = match.getSurvivors()[static_cast<size_t>( index )];
                const float32                      distance = computeDistanceSquared( enemy._position );
                const bool                         bEnemy   = enemy.isAlive() && enemy._team != self._team;
                if ( bEnemy == false || distance > best )
                    continue;
                target = index;
                best   = distance;
            }
            for ( int32 index = 0; index < static_cast<int32>( match.getWildlife().size() ); ++index )
            {
                const AreaSurvivalMatch::Wildlife& wild     = match.getWildlife()[static_cast<size_t>( index )];
                const float32                      distance = computeDistanceSquared( wild._position );
                if ( wild.isAlive() == false || distance > best )
                    continue;
                type   = SurvivalCommandType::Hunt;
                target = index;
                best   = distance;
            }
            if ( target != kNoSurvivalIndex )
                (void)send( type, target, float2{}, hashed_string{} );
        }
        if ( input.wasActionTriggered( _interactAction ) )
        {
            bool bOpened = false;
            for ( int32 index = 0; index < static_cast<int32>( match.getChests().size() ) && bOpened == false; ++index )
            {
                bOpened = send( SurvivalCommandType::Open, index, float2{}, hashed_string{} );
            }
            if ( bOpened == false )
                (void)send( SurvivalCommandType::Gather, 0, float2{}, hashed_string{} );
        }
        if ( input.wasActionTriggered( _craftAction ) )
        {
            for ( const SurvivalGearDef& gear : pCatalog->getGear().getAll() )
            {
                const bool bOwned = self._bag.hasItem( gear._id ) && gear._slot != SurvivalGearSlot::Food;
                if ( bOwned || send( SurvivalCommandType::Craft, 0, float2{}, gear._id ) == false )
                    continue;
                (void)send( SurvivalCommandType::Equip, 0, float2{}, gear._id );
                break;
            }
        }
        if ( input.wasActionTriggered( _useAction ) )
        {
            for ( const SurvivalGearDef& gear : pCatalog->getGear().getAll() )
            {
                if ( send( SurvivalCommandType::Use, 0, float2{}, gear._id ) )
                    break;
            }
        }
    }
} // namespace sw

#include "AreaSurvivalViewComponent.cpp.gen.inl"
