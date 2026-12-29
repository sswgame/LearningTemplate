/**
 * @file ItemBoxComponent.h
 * @brief 닿은 것 · 상호작용한 것에 시드를 고정한 가중치 뽑기로 아이템을 주고 다시 나타나는 아이템 상자입니다(보물 상자 · 낚시터 · 채집 지점도 이것이다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;

    /** @brief 상자를 무엇으로 여는지입니다. */
    ENUM()
    enum class ItemBoxOpenMode : uint8
    {
        Touch = 0, ///< 닿으면 연다(카트의 아이템 상자)
        Use,       ///< 같은 오브젝트의 상호작용(`InteractableComponent`)을 끝낸 쪽에 연다(보물 상자, 낚시터)
        Bump,      ///< 아래에서 위로 부딪힌 것에게 연다(두들기는 블록). 볼륨은 블록 바닥 밑에 얇게 둔다
    };

    /** @brief 아이템 상자의 후보 하나입니다. */
    REFLECT()
    struct SW_GAME_API ItemBoxChoice
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
    };

    /**
     * @class ItemBoxComponent
     * @brief 들어온 것(`TriggerComponent`: 겹침 또는 거리) · 상호작용을 끝낸 것(둘 다 활성자 태그로 거름)이 받을 가방(`IItemCollector`)에 후보 중 가중치로 뽑은 아이템을 넣고(`GimmickUtil::giveItem`), `_respawnDelay` 뒤에 다시 열립니다.
     * @details 보물 상자는 `_openBy = Use` · `_maxOpenCount = 1` · `_bHideWhenOpened = false`(연 채 남는다), 낚시터는 `Use` · `_respawnDelay = 0`(늘 있다)이다. 쓸 수 없는 동안 상호작용도 끈다.
     *          채집 지점(약초 · 광맥 · 나무)은 `Use` 에 `_openCountPerRespawn`(다시 나타날 때까지 열 수 있는 횟수)을 준다. 나무는 `_fallDuration` 동안 마지막에 연 쪽의 반대로
     *          밑동(오브젝트 원점)을 축으로 쓰러진 뒤 사라진다. 쓰러지는 각은 시간의 제곱이고(무너지는 것처럼 빨라진다), 다시 나타나는 시간은 다 쓰러진 뒤부터 센다.
     *          뽑기는 시드(`_seed`)와 지금까지 연 횟수로 정한다. 같은 순서로 열면 같은 아이템이 나오므로 리플레이와 롤백에 쓸 수 있다. 순위 가중치 같은 게임 규칙은
     *          게임의 아이템 규칙(카트 경기 `KartRace` 의 아이템)이 자기 상자로 정한다.
     */
    REFLECT( TickMode = Main, Category = "Gimmick", DisplayName = "Item Box", Tooltip = "Gives a seeded weighted item on touch or use (item box, chest, fishing spot), hides and respawns" )
    class SW_GAME_API ItemBoxComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit ItemBoxComponent( GameObject& owner );
        ~ItemBoxComponent() override = default;

        /** @brief `Use` 면 같은 오브젝트의 상호작용 완료를 듣습니다. 상호작용이 없으면 오류입니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 몸 · 상호작용의 켜짐은 상태에 싣지 않는다 — 되돌린 상태에서 다시 세웁니다. */
        void onStateApplied( bool bRestored ) override;
        /** @brief @p target 에게 엽니다. 겹침 · 상호작용 완료가 부릅니다. 비어 있거나(숨은 동안) 받을 가방이 없거나 차면 열지 않고 무효 이름을 반환합니다. 게임 스레드(틱 밖)에서 부릅니다. */
        hashed_string open( const GameObject& target );

    protected:
        /** @brief `Touch` 면 들어온 것에게 엽니다. 받을 가방이 없는 몸은 조용히 지나갑니다. */
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        /** @brief 같은 오브젝트의 상호작용을 끝낸 쪽(활성자 태그로 거름)에게 엽니다. */
        void handleUsed( const GameObject& user );
        /** @brief 다 쓴 몸을 숨깁니다. `_fallDuration` 이 있으면 @p opener 의 반대쪽으로 쓰러지기를 시작하고, 다 쓰러지면 `stepOnce` 가 숨깁니다. */
        void hideBody( GameObject& owner, const GameObject& opener );
        /** @brief 쓰러진 정도(0 = 서 있음, 1 = 누움)를 트랜스폼에 씁니다. */
        void applyFall( float32 amount );
        FUNCTION( TestCallable )
        void stepOnce();
        /** @brief @p velocity 로 움직이는 몸이 아래에서 두들긴 것인지입니다(올라가는 중). 속도를 모르는 것은 아니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isBumpFromBelow( const optional<float3>& velocity ) { return velocity.has_value() && velocity->_y > 0.0f; }
        FUNCTION( TestCallable )
        bool isAvailable() const { return _respawnStepsLeft <= 0 && ( _maxOpenCount <= 0 || _openCount < _maxOpenCount ); }

    private:
        Subscription _usedSubscription; ///< 상호작용 완료 구독(`handleUsed`)
        PROPERTY( Category = "Item Box", DisplayName = "Open By", Tooltip = "Touch: overlapping opens it; Use: completing this object's interaction opens it" )
        ItemBoxOpenMode _openBy{ ItemBoxOpenMode::Touch };
        PROPERTY( Category = "Item Box", DisplayName = "Max Open Count", Min = 0, Tooltip = "How many times it opens in all (0: no limit)" )
        int32 _maxOpenCount{ 0 };
        PROPERTY( Category = "Item Box", DisplayName = "Hide When Opened", Tooltip = "Hide the body until it respawns (off: the body stays, as an opened chest)" )
        uint8 _bHideWhenOpened : 1;
        PROPERTY( Category = "Item Box", DisplayName = "Choices" )
        vector<ItemBoxChoice> _listChoice{};
        PROPERTY( Category = "Item Box", DisplayName = "Respawn Delay", Min = 0.0, Units = s )
        Duration _respawnDelay;
        PROPERTY( Category = "Item Box", DisplayName = "Open Count Per Respawn", Min = 1, Tooltip = "How many times it opens before it hides and respawns (a gathering node's uses)" )
        int32 _openCountPerRespawn{ 1 };
        PROPERTY( Category = "Item Box", DisplayName = "Fall Duration", Min = 0.0, Tooltip = "Topple away from the last opener over this time before it hides (a felled tree); 0 = hide at once", Units = s )
        Duration _fallDuration{};
        PROPERTY( Category = "Item Box", DisplayName = "Seed" )
        uint32 _seed{ 1u };
        PROPERTY( RuntimeState, Category = "Item Box", DisplayName = "Open Count", Tooltip = "Runtime" )
        int32 _openCount{ 0 };
        PROPERTY( RuntimeState, Category = "Item Box", DisplayName = "Cycle Open Count", Tooltip = "Opens since it last respawned (runtime)" )
        int32 _cycleOpenCount{ 0 };
        PROPERTY( RuntimeState, Category = "Item Box", DisplayName = "Respawn Steps Left", Tooltip = "Runtime" )
        int32 _respawnStepsLeft{ 0 };
        PROPERTY( RuntimeState, Category = "Item Box", DisplayName = "Fall Steps Left", Tooltip = "Runtime" )
        int32 _fallStepsLeft{ 0 };
        PROPERTY( RuntimeState, Category = "Item Box", DisplayName = "Fall Yaw", Tooltip = "Direction it falls toward (runtime)", Units = rad )
        float32 _fallYaw{ 0.0f };
        PROPERTY( RuntimeState, Category = "Item Box", DisplayName = "Standing Rotation", Tooltip = "Local rotation to stand up with again (runtime)", Units = rad )
        float3 _standingRotation{};
    };
} // namespace sw
