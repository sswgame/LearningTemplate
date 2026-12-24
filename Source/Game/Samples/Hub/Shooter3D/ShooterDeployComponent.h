/**
 * @file ShooterDeployComponent.h
 * @brief 플레이어가 놓는 지뢰 · 인계철선입니다. 발밑에 놓고, 적이 감지 범위에 들면 터집니다. 곁에 적의 시체가 있으면 그 시체에 겁니다(부비트랩).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class ShooterEnemyComponent;

    /** @brief 놓은 설치물 하나입니다. */
    REFLECT()
    struct ShooterPlacement
    {
        REFLECT_BODY();

        // 상태 칸 목록(`_listPlacement`)의 원소라 칸마다 역할을 달지 않는다(안쪽 구조체는 Transient 가 아닌 칸을 모두 싣는다).
        PROPERTY()
        GameObjectHandle _object{};
        PROPERTY()
        uint32 _corpseNetID{ 0 }; ///< 부비트랩을 건 적의 복제 객체 번호(0 은 없음)
    };

    /**
     * @class ShooterDeployComponent
     * @brief 플레이어 오브젝트에 함께 붙어 설치물을 놓고 감지합니다. 적의 시체도 들어 옮깁니다.
     * @details 설치물 프리팹은 `TrapComponent`(감지 범위 · 횟수) · `GimmickTriggerComponent` · `ExplosiveBarrelComponent`(폭발)를 가진다 — 폭발 · 연쇄 · 피해는 드럼통과 같은 길이다.
     *          혼자 하는 판에서만 놓는다(설치물은 복제하지 않는다 — 네트 판에 놓으면 보는 사람마다 다른 것이 된다).
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Deploy", Tooltip = "Mines and tripwires the player places at their feet or on a corpse" )
    class ShooterDeployComponent : public GameComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ShooterDeployComponent );

        explicit ShooterDeployComponent( GameObject& owner );
        ~ShooterDeployComponent() override = default;

        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 놓은 것을 모두 걷고 든 시체를 내려놓고 남은 수를 처음으로 돌립니다(판 다시 시작, 틱 뒤). */
        void clearPlacements();

        FUNCTION( Watch = "Shooter.CarryingBody", Tooltip = "True while the first shooter player carries an enemy body" )
        bool    isCarryingBody() const { return _carriedNetID != 0; }
        float32 getCarrySpeedScale() const { return _carrySpeedScale; }

        FUNCTION( Watch = "Shooter.CorpsesFound", Tooltip = "Corpses a living enemy has come across this round" )
        int32 getFoundCorpseCount() const { return _foundCorpseCount; }

        FUNCTION( Watch = "Shooter.MineCount", Tooltip = "Mines the first shooter player can still place" )
        int32 getMineCount() const { return _mineCapacity - _mineUsed; }
        FUNCTION( Watch = "Shooter.TripwireCount", Tooltip = "Tripwires the first shooter player can still place" )
        int32 getTripwireCount() const { return _tripwireCapacity - _tripwireUsed; }

    private:
        void flushDeploy();
        /** @brief 발 앞 @p ahead m(곁에 시체가 있으면 시체)에 @p prefab 을 @p pName 으로 놓습니다. */
        void deploy( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName, float32 ahead, int32& used, int32 capacity );
        void stepPlacements( GameObjectManager& manager );
        /** @brief 드러난 시체를 본 산 적이 있으면 저격수를 부릅니다(시체를 숨길 까닭). */
        void updateFoundCorpse( GameObjectManager& manager );
        void releaseCorpse( GameObjectManager& manager, ShooterPlacement& placement ) const;
        /** @brief 감독이 세운 적 가운데 복제 객체 번호가 @p netObjectID 인 적입니다. 없으면 nullptr 입니다. */
        ShooterEnemyComponent* findEnemy( GameObjectManager& manager, uint32 netObjectID ) const;
        /** @brief @p feet 에서 `_corpseReach` 안의 아직 아무도 쥐지 않은 시체입니다. 없으면 nullptr 입니다. */
        ShooterEnemyComponent* findCorpse( GameObjectManager& manager, const float3& feet ) const;
        /** @brief 곁의 시체를 들거나, 들고 있으면 발밑에 내려놓습니다. */
        void toggleCarry( GameObjectManager& manager );
        /** @brief 든 시체를 플레이어 발밑에 내려놓습니다(들고 있지 않으면 아무것도 하지 않습니다). */
        void dropCarried( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Deploy", DisplayName = "Mine Prefab", Tooltip = "Round trap with an explosive barrel" )
        AssetRef<PrefabAsset> _minePrefab{};
        PROPERTY( Category = "Deploy", DisplayName = "Tripwire Prefab", Tooltip = "Wire trap with an explosive barrel" )
        AssetRef<PrefabAsset> _tripwirePrefab{};
        PROPERTY( Category = "Deploy", DisplayName = "Mines", Min = 0, Tooltip = "Mines carried at the start of a round" )
        int32 _mineCapacity{ 3 };
        PROPERTY( Category = "Deploy", DisplayName = "Tripwires", Min = 0, Tooltip = "Tripwires carried at the start of a round" )
        int32 _tripwireCapacity{ 2 };
        PROPERTY( Category = "Deploy", DisplayName = "Tripwire Ahead", Min = 0.0, Units = m, Tooltip = "A tripwire is strung this far ahead of the player, across the view" )
        float32 _tripwireAhead{ 2.5f };
        PROPERTY( Category = "Deploy", DisplayName = "Corpse Reach", Min = 0.0, Units = m, Tooltip = "A dead enemy within this distance can be carried or takes the placed trap" )
        float32 _corpseReach{ 2.0f };
        PROPERTY( Category = "Deploy", DisplayName = "Carry Speed Scale", Min = 0.0, Max = 1.0, Tooltip = "Walk speed multiplier while carrying a body" )
        float32 _carrySpeedScale{ 0.5f };
        PROPERTY( Category = "Deploy", DisplayName = "Corpse Find Radius", Min = 0.0, Units = m, Tooltip = "A living enemy this close with a clear line finds a lying corpse and calls the sniper (0 = never)" )
        float32 _corpseFindRadius{ 0.0f };
        PROPERTY( Category = "Deploy", DisplayName = "Call Corpse Count", Min = 1, Tooltip = "Found corpses in one round before the enemy sniper is called" )
        int32 _callCorpseCount{ 1 };
        PROPERTY( Category = "Deploy", DisplayName = "Corpse Find Delay", Min = 0.0, Units = s, Tooltip = "Time the player has to hide a fresh corpse before it can be found" )
        Duration _corpseFindDelay{ Duration::fromMilliseconds( 1500 ) };

        // 남은 수 대신 쓴 수를 싣는다 — 첫 값을 `onBeginPlay` 에서 두면 읽은 값을 덮는다.
        PROPERTY( RuntimeState )
        int32 _mineUsed{ 0 };
        PROPERTY( RuntimeState )
        int32 _tripwireUsed{ 0 };
        PROPERTY( RuntimeState )
        int32 _foundCorpseCount{ 0 };
        PROPERTY( RuntimeState )
        vector<ShooterPlacement> _listPlacement{};
        PROPERTY( Transient )
        uint8 _bMineRequested{ SW_FALSE };
        PROPERTY( Transient )
        uint8 _bTripwireRequested{ SW_FALSE };
        PROPERTY( Transient )
        uint8 _bCarryRequested{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint32 _carriedNetID{ 0 }; ///< 들고 있는 시체의 복제 객체 번호(0 은 없음)
    };
} // namespace sw
