/**
 * @file BattleCommandComponent.h
 * @brief 전장 지휘관의 조작입니다. 같은 오브젝트의 폰 버튼으로 분대 명령 · 지원 · 구조 · 적 발견 표시를 내리고, 결투자의 검 · 밀기를 다룹니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

// `BattleCommandComponent` 가 읽는 버튼과 그 입력 액션 이름(`battlefield.input.xml`)을 한 목록에서 낸다.
#define SW_BATTLE_COMMAND_BUTTON_LIST( X ) \
    X( Order, "BattleOrder" )              \
    X( NextSquad, "BattleNextSquad" )      \
    X( NextTarget, "BattleNextTarget" )    \
    X( Support, "BattleSupport" )          \
    X( Rescue, "BattleRescue" )            \
    X( Spot, "BattleSpot" )                \
    X( BladeSwing, "BladeSwing" )          \
    X( ForcePush, "ForcePush" )            \
    X( ForcePull, "ForcePull" )            \
    X( BladeGuard, "BladeGuard" )

namespace sw
{
    class GameObjectManager;

    /**
     * @class BattleCommandComponent
     * @brief 사람의 입력을 `CommanderComponent`(같은 오브젝트)와 결투자 오브젝트의 `Exec` 함수로 잇습니다(배틀필드 커맨더 화면의 조작).
     * @details 버튼 누름은 그 프레임에만 보이므로 매 프레임 틱에서 읽고, 남의 오브젝트를 바꾸는 일은 틱 뒤에 합니다.
     */
    REFLECT( Category = "Match", DisplayName = "Battle Command", Tooltip = "Turns pawn buttons into squad orders, support calls, rescue, spotting and blade / force actions" )
    class SW_GAME_API BattleCommandComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( BattleCommandComponent );

        explicit BattleCommandComponent( GameObject& owner );
        ~BattleCommandComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 지금 고른 분대 번호입니다. 분대 목록이 비었으면 0 입니다. */
        int32 getSelectedSquad() const;
        /** @brief 지금 고른 목표 오브젝트 이름입니다. 목록이 비었으면 빈 글입니다. */
        string getSelectedTarget() const;
        /** @brief 마지막 발견 명령이 찾은 적입니다. */
        const vector<GameObjectHandle>& getFoundEnemies() const { return _listFoundEnemy; }
        /** @brief 아군 중 쓰러진 병사 수입니다(마지막으로 센 값). */
        int32 getDownedCount() const { return _downedCount; }
        /** @brief 발견 명령을 내린 횟수입니다. 표시하는 쪽이 새 명령만 그립니다. */
        int32 getSpotCommandCount() const { return _spotCommandCount; }
        /** @brief 결투자 검의 남은 가드 비율입니다. 검이 없으면 0 입니다. */
        float32 getGuardRatio() const { return _guardRatio; }

    private:
        ENUM()
        enum class Button : uint8
        {
#define SW_BATTLE_COMMAND_BUTTON_ENUMERATOR( id, action ) id,
            SW_BATTLE_COMMAND_BUTTON_LIST( SW_BATTLE_COMMAND_BUTTON_ENUMERATOR )
#undef SW_BATTLE_COMMAND_BUTTON_ENUMERATOR
            Count,
        };
        static constexpr int32 kButtonCount = static_cast<int32>( Button::Count );
        /** @brief `Button` 차례의 입력 액션 이름입니다(`battlefield.input.xml`). */
        static constexpr const utf8* kArrButtonAction[] = {
#define SW_BATTLE_COMMAND_BUTTON_ACTION( id, action ) action,
            SW_BATTLE_COMMAND_BUTTON_LIST( SW_BATTLE_COMMAND_BUTTON_ACTION )
#undef SW_BATTLE_COMMAND_BUTTON_ACTION
        };

        /** @brief 이번 프레임의 버튼을 적용합니다(틱 뒤). */
        void apply( GameObjectManager& manager );
        void orderRescue( GameObjectManager& manager );
        void spotEnemies( GameObjectManager& manager );
        void applyDuelist( GameObjectManager& manager );
        void updateDownedCount( GameObjectManager& manager );
        bool wasPressed( Button button ) const;

    private:
        PROPERTY( Category = "Command", DisplayName = "Squads", Tooltip = "Squad numbers the next-squad button cycles through" )
        vector<int32> _listSquad{};
        PROPERTY( Category = "Command", DisplayName = "Targets", Tooltip = "Object names the next-target button cycles through" )
        vector<string> _listTarget{};
        PROPERTY( Category = "Command", DisplayName = "Duelist", Tooltip = "Object whose energy blade and force power the buttons drive (empty: none)" )
        hashed_string _duelist{};
        PROPERTY( Category = "Command", DisplayName = "Spot Radius", Min = 0.0, Units = m, Tooltip = "Enemies this close to a standing team mate are spotted" )
        float32 _spotRadius{ 20.0f };

        PROPERTY( RuntimeState )
        int32 _squadIndex{ 0 };
        PROPERTY( RuntimeState )
        int32 _targetIndex{ 0 };
        PROPERTY( RuntimeState, Watch = "Command.Orders", Tooltip = "Squad orders given" )
        int32 _orderCount{ 0 };
        PROPERTY( RuntimeState, Watch = "Command.Guard", Tooltip = "True while the guard button holds the blade up" )
        uint8 _bGuardHeld : 1;
        PROPERTY( Transient, ReadOnly, Watch = "Battle.Found", Tooltip = "Enemies found by the last spot command" )
        int32 _foundCount{ 0 };
        PROPERTY( Transient )
        int32 _spotCommandCount{ 0 };
        PROPERTY( Transient )
        float32 _guardRatio{ 0.0f };
        PROPERTY( Transient, ReadOnly, Watch = "Battle.Downed", Tooltip = "Team mates lying downed" )
        int32 _downedCount{ 0 };
        PROPERTY( Transient )
        vector<GameObjectHandle> _listFoundEnemy{};
        PROPERTY( Transient )
        vector<ComponentHandle> _listSoldierScratch{};

        PROPERTY( Transient )
        optional<int32> _arrButtonIndex[kButtonCount]{};
    };
} // namespace sw
