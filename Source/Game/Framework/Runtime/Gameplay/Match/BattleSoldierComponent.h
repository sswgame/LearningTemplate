/**
 * @file BattleSoldierComponent.h
 * @brief 전장 병사입니다. 병과 프리셋(배틀필드 병과), 분대원 위치 부활(배틀필드 분대 부활), 연속 처치 보상(콜 오브 듀티 연속 처치)을 가집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Health/IHealthSource.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnFlow.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /** @brief 부활 판정에 보는 병사 하나입니다. 분대 부활(배틀필드)은 살아 있고 교전 중이 아닌 같은 분대원만 부활 지점이 된다. 씬을 모르는 값 셈이다. */
    struct SquadSpawnMember
    {
        float3 _position{};
        int32  _team{ 0 };
        int32  _squad{ 0 };
        bool   _bAlive{ true };

        /** @brief @p self 가 부활할 수 있는 분대원의 첨자를 @p outListIndex 에 담습니다. */
        static void collectSpawnCandidates( const vector<SquadSpawnMember>& listSoldier, int32 self, float32 engagedRadius, vector<int32>& outListIndex )
        {
            outListIndex.clear();
            const SquadSpawnMember& selfState = listSoldier[static_cast<size_t>( self )];
            for ( int32 index = 0; index < static_cast<int32>( listSoldier.size() ); ++index )
            {
                const SquadSpawnMember& other      = listSoldier[static_cast<size_t>( index )];
                const bool              bSameSquad = other._team == selfState._team && other._squad == selfState._squad;
                const bool              bStanding  = index != self && other._bAlive;
                const bool              bCandidate = bSameSquad && bStanding;
                if ( bCandidate && isEngaged( listSoldier, other, engagedRadius ) == false )
                    outListIndex.push_back( index );
            }
        }

    private:
        /** @brief @p member 의 수평 @p radius 안에 살아 있는 적이 있으면 교전 중입니다. */
        static bool isEngaged( const vector<SquadSpawnMember>& listSoldier, const SquadSpawnMember& member, float32 radius )
        {
            for ( const SquadSpawnMember& other : listSoldier )
            {
                if ( other._team == member._team || other._bAlive == false )
                    continue;
                if ( float3::getHorizontalDistance( member._position, other._position ) <= radius )
                    return true;
            }
            return false;
        }
    };

    /** @brief 병과 하나입니다. 총의 세기 · 사거리 · 간격, 이동 속도, 가방에 넣는 아이템이 다릅니다. */
    REFLECT()
    struct SW_GAME_API LoadoutPreset
    {
        REFLECT_BODY();
        PROPERTY( Required )
        hashed_string _id;
        PROPERTY( Min = 0.0 )
        float32 _damage{ 10.0f };
        PROPERTY( Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _range{ 10.0f };
        PROPERTY( Min = 0.05, Units = s )
        Duration _fireInterval{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Min = 0.0 )
        float32 _moveSpeed{ 3.0f };
        PROPERTY()
        vector<ItemStack> _listItem{};
    };

    /** @brief 연속 처치 보상 하나입니다. `_kills` 를 이어 간 순간 프리팹을 놓습니다(폭격 · 드론). */
    REFLECT()
    struct SW_GAME_API KillStreakReward
    {
        REFLECT_BODY();
        PROPERTY( Min = 1 )
        int32 _kills{ 3 };
        PROPERTY( Tooltip = "Spawn at the last victim; otherwise beside the owner" )
        bool _bAtTarget{ true };
        PROPERTY( Required )
        AssetRef<PrefabAsset> _prefab{};
    };

    /**
     * @class BattleSoldierComponent
     * @brief 병사 한 명입니다. 사거리 안의 가장 가까운 적을 쏘고, 적이 없으면 지휘관이 준 자리로 걷고, 죽으면 분대원 곁에서 다시 나옵니다.
     * @details 남의 오브젝트를 읽고 바꾸므로 셈은 틱 뒤 게임 스레드에서 고정 걸음마다 합니다.
     */
    REFLECT( Category = "Match", DisplayName = "Battle Soldier", Tooltip = "Squad soldier with a class preset, squad respawn and kill streak rewards" )
    class SW_GAME_API BattleSoldierComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( BattleSoldierComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit BattleSoldierComponent( GameObject& owner );
        ~BattleSoldierComponent() override = default;

        void onRegister( GameObjectManager& manager ) override;
        void onPostLoad() override;
        void onUnregister( GameObjectManager& manager ) override;
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        void          receiveHit( const HitInfo& hit );
        HealthReading getHealthReading() const;

        /** @brief 병과를 바꿉니다. 앞 병과의 아이템을 빼고 새 병과의 아이템을 넣습니다. 없는 병과면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Match", DevCommand )
        bool selectClass( const string& classID );
        /** @brief 곧바로 죽입니다. 이미 죽었으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Match", DevCommand )
        bool eliminate();
        /** @brief 체력을 모두 깎습니다(기절 규칙이면 쓰러지고 아니면 죽는다). 서 있지 않거나 무적이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Match", DevCommand )
        bool wound();
        /** @brief 지휘관의 이동 명령입니다. */
        void orderMove( const float3& position );

        int32 getTeam() const { return _team; }
        int32 getSquad() const { return _squad; }
        bool  isAlive() const { return _health.isAlive(); }
        bool  isDowned() const { return _health.isDowned(); }

    private:
        void queueStep() { ++_pendingStepCount; }
        /** @brief 쌓인 걸음만큼 흘립니다. 게임 스레드, 틱 밖. */
        void advance( GameObjectManager& manager );
        void advanceStep( GameObjectManager& manager );
        void respawn( GameObjectManager& manager );
        void advanceDowned( GameObjectManager& manager, GameSeconds stepTime );
        void applyHit( float32 damage, BattleSoldierComponent* pAttacker );
        /** @brief 서 있다가 쓰러진 순간입니다(기절 · 죽음 공통). */
        void fall( BattleSoldierComponent* pKiller );
        void die( BattleSoldierComponent* pKiller );
        void creditKill( const float3& victimPosition );
        void spawnRewards( GameObjectManager& manager );
        void grantItems( const LoadoutPreset& preset );
        void takeItems( const LoadoutPreset& preset );

        const LoadoutPreset* findPreset( const hashed_string& classID ) const;
        /** @brief 지금 자리에서 @p radius 안의 선 병사 가운데, 편이 같으면(@p bSameTeam) 분대원 · 아니면 적인 가장 가까운 병사입니다(자기는 뺀다). 같은 거리면 나중에 등록한 쪽입니다. */
        BattleSoldierComponent* findNearest( const GameObjectManager& manager, float32 radius, bool bSameTeam );
        float3                  getPosition() const;
        void                    setPosition( const float3& position );

    private:
        PROPERTY( Category = "Soldier", DisplayName = "Team", Min = 0 )
        int32 _team{ 0 };
        PROPERTY( Category = "Soldier", DisplayName = "Squad", Min = 0 )
        int32 _squad{ 0 };
        PROPERTY( Category = "Soldier", DisplayName = "Classes" )
        vector<LoadoutPreset> _listPreset{};
        PROPERTY( Category = "Soldier", DisplayName = "Class", Required )
        hashed_string _classID;
        PROPERTY( Category = "Soldier", DisplayName = "Kill Streak Rewards" )
        vector<KillStreakReward> _listReward{};
        PROPERTY( Category = "Soldier", DisplayName = "Respawn Delay", Min = 0.0, Units = s )
        Duration _respawnDelay{ Duration::fromSeconds( 3 ) };
        PROPERTY( Category = "Soldier", DisplayName = "Spawn Protection", Min = 0.0, Units = s )
        Duration _spawnProtection{ Duration::fromSeconds( 1 ) };
        PROPERTY( Category = "Soldier", DisplayName = "Engaged Radius", Min = 0.0, Units = m, Tooltip = "A squad mate with an enemy this close cannot be spawned on", Meta = "Shape=Sphere" )
        float32 _engagedRadius{ 8.0f };
        PROPERTY( Category = "Soldier", DisplayName = "Revive Radius", Min = 0.0, Units = m, Tooltip = "A standing team mate this close revives a downed soldier", Meta = "Shape=Sphere" )
        float32 _reviveRadius{ 2.0f };
        PROPERTY( Category = "Soldier", DisplayName = "Health Rules", Tooltip = "Downed Enabled lets a squad mate revive instead of dying at zero health" )
        HealthRules _healthRules{};

        PROPERTY( RuntimeState )
        HealthStateMachine _health{};
        PROPERTY( RuntimeState )
        RespawnFlow _respawn{};
        PROPERTY( RuntimeState )
        Countdown _fireWait{};
        PROPERTY( RuntimeState )
        float3 _basePosition{};
        PROPERTY( RuntimeState )
        float3 _orderPosition{};
        PROPERTY( RuntimeState )
        uint8 _bHasOrder : 1;
        PROPERTY( RuntimeState, Watch = "Battle.Kills", Tooltip = "Enemies this soldier killed" )
        int32 _kills{ 0 };
        PROPERTY( RuntimeState, Watch = "Battle.Deaths", Tooltip = "Times this soldier died" )
        int32 _deaths{ 0 };
        PROPERTY( RuntimeState, Watch = "Battle.Streak", Tooltip = "Kills since the last death" )
        int32 _streak{ 0 };
        PROPERTY( RuntimeState, Watch = "Battle.SquadSpawns", Tooltip = "Respawns beside a squad mate" )
        int32 _squadSpawns{ 0 };
        PROPERTY( RuntimeState, Watch = "Battle.Revives", Tooltip = "Times a team mate revived this soldier" )
        int32 _revives{ 0 };
        PROPERTY( RuntimeState )
        int32 _pendingStepCount{ 0 };
        PROPERTY( RuntimeState )
        vector<int32> _listPendingReward{}; ///< 놓을 보상의 첨자. 처치가 이 병사의 틱 뒤 처리보다 늦으면 다음 틱이 놓는다
        PROPERTY( RuntimeState )
        vector<float3> _listPendingRewardPosition{};
        PROPERTY( NoSave )
        vector<ComponentHandle> _listSoldierScratch{};
        PROPERTY( NoSave )
        vector<Component*> _listNearScratch{};
        PROPERTY( NoSave )
        SlotHandle _spatialEntry{}; ///< 씬 공간 색인의 항목

        PROPERTY( Interface = IHittable )
        HitReceiverPort<BattleSoldierComponent> _hitReceiverPort{ *this };
        PROPERTY( Interface = IHealthSource )
        HealthSourcePort<BattleSoldierComponent> _healthSourcePort{ *this };
    };
} // namespace sw
