#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Action/AreaSurvival/Component/AreaSurvivalGameModeComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AreaSurvivalViewComponent
     * @brief 구역 생존의 클라이언트 몫 — 입력 맵 액션을 플레이어 명령으로 바꾸고, 씬의 표지 오브젝트를 생존자 · 야생 동물 자리에 놓습니다.
     * @details 공격은 가장 가까운 적 · 야생, 상호 작용은 손 닿는 상자(없으면 채집), 제작은 지금 만들 수 있는 첫 장비(만들면 장착), 사용은 첫 음식이다.
     *          shortcut: 가방 · 제작 목록 · 지도 HUD 는 없다. 조작이 늘 때 HUD 뷰모델을 붙인다.
     */
    REFLECT( Category = "AreaSurvival", DisplayName = "Area Survival View", Tooltip = "Client side of an area survival match: sends input commands to the Area Survival Game Mode on the same object and places marker objects on the units" )
    class AreaSurvivalViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit AreaSurvivalViewComponent( GameObject& owner );
        ~AreaSurvivalViewComponent() override = default;

    private:
        void updateView( GameObjectManager& manager, AreaSurvivalGameModeComponent& director );
        void submitInput( const GameModeInput& input, AreaSurvivalGameModeComponent& director ) const;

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

    void AreaSurvivalViewComponent::updateView( GameObjectManager& manager, AreaSurvivalGameModeComponent& director )
    {
        dispatchInput( manager, director );
        const AreaSurvivalMatch& match = director.getMatch();
        for ( size_t index = 0; index < match.getSurvivors().size() && index < _listSurvivorMarker.size(); ++index )
        {
            const Survivor& survivor = match.getSurvivors()[index];
            const float32   height   = survivor.isAlive() ? kSurvivorHeight : kHiddenHeight;
            placeRoot( manager, _listSurvivorMarker[index], AbsolutePosition::fromGround( survivor._position, height ), float3( 1.0f, 2.0f, 1.0f ) );
        }
        for ( size_t index = 0; index < match.getWilds().size() && index < _listWildMarker.size(); ++index )
        {
            const SurvivalWild& wild   = match.getWilds()[index];
            const float32       height = wild.isAlive() ? kWildHeight : kHiddenHeight;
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
        const auto send = [&director]( SurvivalCommandKind kind, int32 value, const float2& point, const hashed_string& id )
        {
            SurvivalCommand command;
            command._kind  = kind;
            command._value = value;
            command._point = point;
            command._id    = id;
            return director.submitPlayerCommand( command );
        };
        const Survivor& self = match.getSurvivors()[AreaSurvivalGameModeComponent::kPlayer];
        const float2    move = input.getVector2D( _moveAction );
        if ( move._x != 0.0f || move._y != 0.0f )
        {
            const float2 goal{ self._position._x + move._x * kMoveLead, self._position._y + move._y * kMoveLead };
            (void)send( SurvivalCommandKind::Move, 0, goal, hashed_string{} );
        }

        const auto computeDistanceSquared = [&self]( const float2& point )
        {
            const float32 dx = point._x - self._position._x;
            const float32 dy = point._y - self._position._y;
            return dx * dx + dy * dy;
        };
        if ( input.wasActionTriggered( _attackAction ) )
        {
            SurvivalCommandKind kind   = SurvivalCommandKind::Attack;
            int32               target = kNoSurvivalIndex;
            float32             best   = kAimRange * kAimRange;
            for ( int32 index = 0; index < static_cast<int32>( match.getSurvivors().size() ); ++index )
            {
                const Survivor& enemy    = match.getSurvivors()[static_cast<size_t>( index )];
                const float32   distance = computeDistanceSquared( enemy._position );
                const bool      bEnemy   = enemy.isAlive() && enemy._team != self._team;
                if ( bEnemy == false || distance > best )
                    continue;
                target = index;
                best   = distance;
            }
            for ( int32 index = 0; index < static_cast<int32>( match.getWilds().size() ); ++index )
            {
                const SurvivalWild& wild     = match.getWilds()[static_cast<size_t>( index )];
                const float32       distance = computeDistanceSquared( wild._position );
                if ( wild.isAlive() == false || distance > best )
                    continue;
                kind   = SurvivalCommandKind::Hunt;
                target = index;
                best   = distance;
            }
            if ( target != kNoSurvivalIndex )
                (void)send( kind, target, float2{}, hashed_string{} );
        }
        if ( input.wasActionTriggered( _interactAction ) )
        {
            bool bOpened = false;
            for ( int32 index = 0; index < static_cast<int32>( match.getChests().size() ) && bOpened == false; ++index )
            {
                bOpened = send( SurvivalCommandKind::Open, index, float2{}, hashed_string{} );
            }
            if ( bOpened == false )
                (void)send( SurvivalCommandKind::Gather, 0, float2{}, hashed_string{} );
        }
        if ( input.wasActionTriggered( _craftAction ) )
        {
            for ( const SurvivalGearDef& gear : pCatalog->getGears().getAll() )
            {
                const bool bOwned = self._bag.hasItem( gear._id ) && gear._slot != SurvivalGearSlot::Food;
                if ( bOwned || send( SurvivalCommandKind::Craft, 0, float2{}, gear._id ) == false )
                    continue;
                (void)send( SurvivalCommandKind::Equip, 0, float2{}, gear._id );
                break;
            }
        }
        if ( input.wasActionTriggered( _useAction ) )
        {
            for ( const SurvivalGearDef& gear : pCatalog->getGears().getAll() )
            {
                if ( send( SurvivalCommandKind::Use, 0, float2{}, gear._id ) )
                    break;
            }
        }
    }
} // namespace sw

#include "AreaSurvivalViewComponent.cpp.gen.inl"
