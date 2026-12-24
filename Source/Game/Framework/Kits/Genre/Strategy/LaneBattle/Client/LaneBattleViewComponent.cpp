#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/Component/LaneBattleGameModeComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class LaneBattleViewComponent
     * @brief 공격로 대전의 클라이언트 몫 — 입력 맵 액션을 플레이어 명령으로 바꾸고, 씬의 표지 오브젝트를 챔피언 · 건물 · 그 밖의 유닛 자리에 놓습니다.
     * @details 겨눔은 가장 가까운 보이는 적이다(지점 · 방향 · 대상 모두). 밴픽은 Q 를 누를 때마다 남은 첫 챔피언을 고르거나 금지한다.
     *          shortcut: 마우스 지점 겨눔 · 상점 화면 · HUD 는 없다. 조작이 늘 때 벨모라 전투 뷰처럼 커서 지점과 HUD 뷰모델을 붙인다.
     */
    REFLECT( Category = "LaneBattle", DisplayName = "Lane Battle View", Tooltip = "Client side of a lane battle: sends input commands to the Lane Battle Game Mode on the same object and places marker objects on the units" )
    class LaneBattleViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit LaneBattleViewComponent( GameObject& owner );
        ~LaneBattleViewComponent() override = default;

    private:
        void updateView( GameObjectManager& manager, LaneBattleGameModeComponent& director );
        void submitInput( const GameModeInput& input, LaneBattleGameModeComponent& director ) const;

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
        static constexpr float32 kAimForward     = 4.0f;  ///< 적이 없을 때 겨누는 앞쪽 거리(m)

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
        PROPERTY( Category = "Scene", DisplayName = "Champion Markers", Tooltip = "Objects shown as the champions, in champion order" )
        vector<GameObjectHandle> _listChampionMarker{};
        PROPERTY( Category = "Scene", DisplayName = "Unit Markers", Tooltip = "Objects shown as the other living units; units beyond the count are not shown" )
        vector<GameObjectHandle> _listUnitMarker{};
    };

    LaneBattleViewComponent::LaneBattleViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&LaneBattleViewComponent::updateView, &LaneBattleViewComponent::submitInput>() )
    {
    }

    void LaneBattleViewComponent::updateView( GameObjectManager& manager, LaneBattleGameModeComponent& director )
    {
        dispatchInput( manager, director );
        const LaneBattleMatch& match    = director.getMatch();
        size_t                 champion = 0;
        for ( const LaneChampion& entry : match.getChampions() )
        {
            if ( champion >= _listChampionMarker.size() || entry._unit == kNoLaneIndex )
                break;
            const LaneUnit& unit   = match.getUnits()[static_cast<size_t>( entry._unit )];
            const float32   height = unit.isAlive() ? kChampionHeight : kHiddenHeight;
            placeRoot( manager, _listChampionMarker[champion++], AbsolutePosition::fromGround( unit._position, height ), float3( kChampionWidth, kChampionTall, kChampionWidth ) );
        }
        size_t marker = 0;
        for ( const LaneUnit& unit : match.getUnits() )
        {
            if ( marker >= _listUnitMarker.size() )
                break;
            if ( unit.isAlive() == false || unit._kind == LaneUnitKind::Champion )
                continue;
            const bool    bBuilding = unit._kind == LaneUnitKind::Turret || unit._kind == LaneUnitKind::Nexus;
            const float32 height    = bBuilding ? kBuildingTall : kUnitTall;
            const float32 width     = bBuilding ? kBuildingWidth : kUnitWidth;
            placeRoot( manager, _listUnitMarker[marker++], AbsolutePosition::fromGround( unit._position, height * 0.5f ), float3( width, height, width ) );
        }
        for ( ; marker < _listUnitMarker.size(); ++marker )
        {
            placeRoot( manager, _listUnitMarker[marker], AbsolutePosition::fromGround( float2{}, kHiddenHeight ), float3( kHiddenSize, kHiddenSize, kHiddenSize ) );
        }
    }

    void LaneBattleViewComponent::submitInput( const GameModeInput& input, LaneBattleGameModeComponent& director ) const
    {
        const LaneBattleMatch&   match    = director.getMatch();
        const LaneBattleCatalog* pCatalog = match.getCatalog();
        if ( pCatalog == nullptr )
            return;
        // 판이 거절하는 명령(쿨다운 · 차례 아님 · 돈 부족)은 false 다. 차례로 내 보는 자리는 첫 성공에서 멈춘다.
        const auto send = [&director]( LaneCommandKind kind, int32 slot, int32 value, const float2& point, const hashed_string& id )
        {
            LaneCommand command;
            command._kind  = kind;
            command._slot  = slot;
            command._value = value;
            command._point = point;
            command._id    = id;
            return director.submitPlayerCommand( command );
        };
        if ( match.getPhase() == LanePhase::Draft )
        {
            if ( input.wasActionTriggered( _qAction ) )
            {
                for ( const LaneChampionDef& choice : pCatalog->getChampions().getAll() )
                {
                    if ( send( LaneCommandKind::Draft, 0, 0, float2{}, choice._id ) )
                        break;
                }
            }
            return;
        }
        const LaneChampion& champion = match.getChampions()[LaneBattleGameModeComponent::kPlayer];
        const LaneUnit&     self     = match.getUnits()[static_cast<size_t>( champion._unit )];
        const float2        move     = input.getVector2D( _moveAction );
        if ( move._x != 0.0f || move._y != 0.0f )
        {
            const float2 goal{ self._position._x + move._x * kMoveLead, self._position._y + move._y * kMoveLead };
            (void)send( LaneCommandKind::Move, 0, 0, goal, hashed_string{} );
        }

        int32   target = kNoLaneIndex;
        float32 best   = kAimRange * kAimRange;
        for ( int32 index = 0; index < static_cast<int32>( match.getUnits().size() ); ++index )
        {
            const LaneUnit& unit     = match.getUnits()[static_cast<size_t>( index )];
            const float32   dx       = unit._position._x - self._position._x;
            const float32   dy       = unit._position._y - self._position._y;
            const float32   distance = dx * dx + dy * dy;
            const bool      bEnemy   = unit.isAlive() && unit._team != champion._team;
            const bool      bCloser  = bEnemy && distance <= best;
            if ( bCloser == false || match.isVisible( champion._team, index ) == false )
                continue;
            target = index;
            best   = distance;
        }
        const bool   bTarget = target != kNoLaneIndex;
        const float2 aim     = bTarget ? match.getUnits()[static_cast<size_t>( target )]._position : float2{ self._position._x, self._position._y + kAimForward };

        const hashed_string* const arrCast[] = { &_qAction, &_wAction, &_eAction, &_rAction, &_spellAction, &_wardAction };
        for ( int32 slot = 0; slot <= LaneBattleMatch::kCastWard; ++slot )
        {
            if ( input.wasActionTriggered( *arrCast[slot] ) == false )
                continue;
            if ( slot < LaneChampion::kSkillSlots )
                (void)send( LaneCommandKind::LearnSkill, slot, 0, float2{}, hashed_string{} );
            (void)send( LaneCommandKind::Cast, slot, target, aim, hashed_string{} );
        }
        if ( input.wasActionTriggered( _recallAction ) )
            (void)send( LaneCommandKind::Recall, 0, 0, float2{}, hashed_string{} );
        if ( input.wasActionTriggered( _buyAction ) )
        {
            for ( const LaneItemDef& item : pCatalog->getItems().getAll() )
            {
                if ( send( LaneCommandKind::Buy, 0, 0, float2{}, item._id ) )
                    break;
            }
        }
    }
} // namespace sw

#include "LaneBattleViewComponent.cpp.gen.inl"
