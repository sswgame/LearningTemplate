/**
 * @file TurretComponent.h
 * @brief 시야 안의 태그 대상을 골라 돌고 쏘는 포탑과 그 탄이 묻는 세계입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneTeleportCursor.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRaycastQuery;
    struct SurfaceTypeCatalog;

    /** @brief 포탑 탄이 맞힐 대상 하나입니다(이번 스텝의 자리와 오브젝트). */
    struct TurretShotTarget
    {
        float3 _position{};
        uint64 _objectID{ 0 };
    };

    /**
     * @class TurretShotWorld
     * @brief 포탑 탄이 묻는 세계입니다. 대상은 구(`_other` 는 목록 번호)이고, 대상이 아닌 막는 바디(벽 · 문)는 표면입니다.
     * @details 발사 순간의 시야만 보지 않는다 — 걸음마다 선분을 막는 질의(`IRaycastQuery`)에 묻으므로 쏜 뒤 생긴 벽에 탄이 맞아 끝난다.
     *          대상의 몸(물리 바디)은 막지 않는다. 쏜 포탑 자신은 건너뛴다. 언리얼 ProjectileMovement 가 매 이동을 스윕하는 것과 같은 자리다(기억에 의존한 비교).
     */
    class SW_GAME_API TurretShotWorld final : public IProjectileWorld
    {
    public:
        TurretShotWorld( const vector<TurretShotTarget>& listTarget, float32 hitRadius, const IRaycastQuery& blockers, uint64 ownerID );

        /** @brief 표면 반응 · 수면 · 박힘을 켭니다. 켜지 않은 세계의 탄은 막히면 끝납니다. 인자는 이 객체보다 오래 살아야 합니다. */
        void setSurfaceContext( const GameObjectManager& manager, const SurfaceTypeCatalog& table, const TagContainer& shotTags );
        /** @brief 탄의 폭발이 힘장에 주는 중심 속도 변화(m/s)입니다. 0 이면 바람이 없습니다. */
        void setBlastWindSpeed( float32 windSpeed ) { _blastWindSpeed = windSpeed; }
        /** @brief 이번 걸음에 날아간 구간(남은 탄과 끝난 탄)의 연막 구멍을 냅니다. @p listEvent 는 그 걸음의 `step` 결과입니다. */
        static void publishSmokeHoles( const GameObjectManager& manager, const ProjectileSimulation& simulation, const vector<ProjectileEvent>& listEvent );

        bool                      tryGetTargetPoint( const ProjectileState& projectile, float3& outPoint ) const override;
        bool                      sweep( const ProjectileState& projectile, const float3& from, const float3& to, ProjectileHit& outHit ) const override;
        const SurfaceReactionDef* findSurfaceReaction( const ProjectileState& projectile, const ProjectileHit& hit, const SurfaceContact& contact ) const override;
        bool                      trySampleField( const float3& position, PhysicsFieldSample& outSample ) const override;
        bool                      tryGetAnchorTransform( uint64 objectID, float4x4& outWorld ) const override;

        /**
         * @brief 탄 사건 하나의 표면 반응(틱 뒤)과 맞음 · 범위 피해를 냅니다. 포탑과 붙잡는 힘장이 함께 씁니다.
         * @return 피해를 준 대상 수입니다.
         */
        uint32 applyEvent( const GameObjectManager& manager, GameObject& instigator, const ProjectileEvent& event, const hashed_string& damageType ) const;

    private:
        bool isTarget( uint64 objectID ) const;
        /** @brief 대상 구와 막는 바디 가운데 먼저 닿는 것입니다. */
        bool sweepSolid( const ProjectileState& projectile, const float3& from, const float3& to, ProjectileHit& outHit ) const;
        /** @brief 선분이 위에서 아래로 수면을 지나면 그 점을 답합니다. */
        bool tryHitWater( const float3& from, const float3& to, ProjectileHit& outHit ) const;

    private:
        const vector<TurretShotTarget>& _listTarget;
        const IRaycastQuery&            _blockers;
        const GameObjectManager*        _pManager;  ///< 표면 문맥(`setSurfaceContext`). nullptr 면 반응 없는 세계
        const SurfaceTypeCatalog*       _pTable;    ///< 표면 문맥
        const TagContainer*             _pShotTags; ///< 표면 문맥 — 반응 줄의 태그 조건
        uint64                          _ownerID;
        float32                         _hitRadius;
        float32                         _blastWindSpeed;
    };

    /**
     * @class TurretComponent
     * @brief 사거리, 시야각, 시야 안에서 태그(`_targetTags`)를 가진 가장 가까운 것을 고르고(`InteractionView` 와 같은 방식), 요를 `_turnSpeed` 로 돌립니다.
     *        `_aimTolerance` 안에 들어오면 `_fireInterval` 마다 쏩니다. `_projectileSpeed` 가 0 이면 히트스캔이고(시야 광선이 대상에 닿으면 피해), 0 보다 크면 날아가는 탄입니다.
     * @details 회로의 Enable 노드로 켜고 끈다(오브젝트 켜기). 요는 소유자 로컬 회전의 Y 이다(3D). 스텝은 60 Hz 이다.
     *          날아가는 탄은 대상의 속도(스텝 사이 자리 차이)로 앞을 겨눈다(`tryComputeAim` → `Ballistics`). 언리얼 `SuggestProjectileVelocity` 의 자리다(기억에 의존한 비교).
     *          따라잡을 수 없거나 닿지 않는 대상에는 쏘지 않는다. 날아가는 중인 탄은 값 목록(`ProjectileSimulation`)이고 상태로 싣는다(자리는 절대) — 불러온 뒤에도 날아와 맞는다.
     *          날아가는 탄은 걸음마다 막는 것을 본다(`TurretShotWorld`) — 쏜 뒤 끼어든 벽에 맞아 끝난다.
     */
    REFLECT( TickMode = Main, Category = "Gimmick", DisplayName = "Turret", Tooltip = "Picks the nearest visible tagged target, turns, fires hitscan shots" )
    class SW_GAME_API TurretComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TurretComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit TurretComponent( GameObject& owner );
        ~TurretComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief `_recoverRadius` 안의 박힌 탄을 거둡니다. 거둔 수는 `_recoveredCount` 에 쌓입니다. */
        FUNCTION( Category = "Turret", DevCommand )
        void recoverStuck();
        /** @brief 지난 스텝의 대상 자리와 날아가는 탄을 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;
        /** @brief 날아가는 탄과 지난 대상의 자리입니다(대상 · 쿨다운 · 쏜 수는 상태 칸). 탄도 지난 대상도 없으면 쓰는 것이 없다. */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

        /** @brief @p center 에서 @p radius 안의 날아가는 탄을 많아야 @p maxCount 개 빼서 @p outListProjectile 에 담습니다(붙잡기). 뺀 수를 돌려줍니다. */
        uint32 takeProjectiles( const float3& center, float32 radius, uint32 maxCount, vector<ProjectileState>& outListProjectile )
        {
            return _projectiles.takeFlying( center, radius, maxCount, outListProjectile );
        }

        const TagContainer& getShotTags() const { return _shotTags; }
        GameObjectHandle    getTarget() const { return _target; }

    private:
        /** @brief 날아가는 탄을 한 걸음 옮기고 닿은 대상에 피해를 줍니다. `_listTagged` 를 이번 스텝의 대상 목록으로 씁니다. */
        void stepProjectiles( GameObject& owner );
        /** @brief 탄 사건 하나를 피해 · 셈 · 표면 반응으로 옮깁니다. */
        void handleProjectileEvent( GameObject& owner, const TurretShotWorld& world, const ProjectileEvent& event );
        /** @brief @p owner 의 좌석 가운데 누가 앉은 것이 있는지입니다. */
        static bool hasRider( const GameObject& owner );
        /** @brief 지금 겨눈 쪽으로 한 발 쏩니다. */
        void fireAt( GameObject& owner, const GameObject& victim, const float3& origin, const float3& direction );
        /** @brief 날아가는 탄 한 발을 @p direction 으로 띄웁니다. */
        void launchShot( const float3& origin, const float3& direction );
        FUNCTION( TestCallable )
        void stepOnce();

        /**
         * @brief 대상을 맞힐 겨눌 곳과 발사 방향을 구합니다. @p projectileSpeed 가 0 이면(히트스캔) 대상 그 자리, 아니면 앞을 겨눈 자리이고, @p gravityScale 이 0 보다 크면 낮은 포물선입니다.
         * @return 맞힐 수 있으면 true 입니다. 따라잡지 못하거나 포물선이 닿지 않으면 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool tryComputeAim( const float3& origin, const float3& targetPosition, const float3& targetVelocity, float32 projectileSpeed, float32 gravityScale,
                                   float3& outAimPoint, float3& outDirection );

    private:
        PROPERTY( Category = "Turret", DisplayName = "Target Tags" )
        TagContainer _targetTags{};
        PROPERTY( Category = "Turret", DisplayName = "Range", Min = 0.0, Units = m )
        float32 _range{ 15.0f };
        PROPERTY( Category = "Turret", DisplayName = "View Angle", Min = 0.0, Tooltip = "Half angle it can see, 0 sees all around", Meta = "Shape=Sector, ShapeRange=_range" )
        Radians _viewAngle{};
        PROPERTY( Category = "Turret", DisplayName = "Turn Speed", Min = 0.0, Units = "rad/s" )
        float32 _turnSpeed{ MathUtil::kPi };
        PROPERTY( Category = "Turret", DisplayName = "Aim Tolerance", Min = 0.0, Meta = "Shape=None" )
        Radians _aimTolerance{ Radians::fromDegrees( 5.0f ) };
        PROPERTY( Category = "Turret", DisplayName = "Fire Interval", Min = 0.01, Units = s )
        Duration _fireInterval{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Category = "Turret", DisplayName = "Damage", Min = 0.0 )
        float32 _damage{ 10.0f };
        PROPERTY( Category = "Turret", DisplayName = "Projectile Speed", Min = 0.0, Tooltip = "0 fires hitscan shots; above 0 the shot flies and the turret leads moving targets", Units = "m/s" )
        float32 _projectileSpeed{ 0.0f };
        PROPERTY( Category = "Turret", DisplayName = "Projectile Gravity Scale", Min = 0.0, Tooltip = "Scene gravity multiplier on the flying shot; above 0 the turret aims along an arc" )
        float32 _projectileGravityScale{ 0.0f };
        PROPERTY( Category = "Turret", DisplayName = "Hit Radius", Min = 0.01, Tooltip = "A flying shot hits a target within this distance of its origin", Units = m, Meta = "Shape=None" )
        float32 _hitRadius{ 0.6f };
        PROPERTY( Category = "Turret", DisplayName = "Shot Tags", Tooltip = "Tags of the flying shot; surface reaction rows select by them" )
        TagContainer _shotTags{};
        PROPERTY( Category = "Turret", DisplayName = "Projectile Density", Min = 0.01, Tooltip = "Density of the flying shot (water = 1); decides whether it floats" )
        float32 _projectileDensity{ 7.8f };
        PROPERTY( Category = "Turret", DisplayName = "Blast Radius", Min = 0.0, Tooltip = "A flying shot that ends on a hit damages targets within this radius and clears smoke there", Units = m, Meta = "Shape=None" )
        float32 _projectileBlastRadius{ 0.0f };
        PROPERTY( Category = "Turret", DisplayName = "Blast Wind Speed", Min = 0.0, Units = "m/s",
                  Tooltip = "Outward speed the shot's blast gives effects, cloth, rigid bodies and characters within the radius (0 = none)" )
        float32 _projectileBlastWindSpeed{ 0.0f };
        PROPERTY( Category = "Turret", DisplayName = "Recover Radius", Min = 0.0, Tooltip = "recoverStuck picks up stuck shots within this radius", Units = m, Meta = "Shape=Sphere" )
        float32 _recoverRadius{ 3.0f };
        PROPERTY( Category = "Turret", DisplayName = "Fire Forward", Tooltip = "Fire along the forward axis every interval instead of at tagged targets" )
        uint8 _bFireForward : 1;
        PROPERTY( Category = "Turret", DisplayName = "Needs Rider", Tooltip = "Vehicle gun: acts only while a seat on this object is occupied" )
        uint8 _bNeedsRider : 1;
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Stick Count", Tooltip = "Runtime" )
        int32 _stickCount{ 0 };
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Bounce Count", Tooltip = "Runtime" )
        int32 _bounceCount{ 0 };
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Pierce Count", Tooltip = "Runtime" )
        int32 _pierceCount{ 0 };
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Sink Count", Tooltip = "Runtime" )
        int32 _sinkCount{ 0 };
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Destroy Count", Tooltip = "Runtime" )
        int32 _destroyCount{ 0 };
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Explode Count", Tooltip = "Runtime" )
        int32 _explodeCount{ 0 };
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Recovered Count", Tooltip = "Runtime" )
        int32 _recoveredCount{ 0 };
        PROPERTY( NoSave )
        SharedAssetRef<SurfaceTypeCatalog> _surfaceTableRef{}; ///< 탄 맞음의 반응 줄을 찾는 기본 표면 표
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Target", Tooltip = "Runtime" )
        GameObjectHandle _target{};
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Cooldown Steps", Tooltip = "Runtime" )
        int32 _cooldownSteps{ 0 };
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Shot Count", Tooltip = "Runtime" )
        int32 _shotCount{ 0 };
        PROPERTY( RuntimeState, Category = "Turret", DisplayName = "Hit Count", Tooltip = "Runtime" )
        int32 _hitCount{ 0 };

        PROPERTY( NoSave )
        SceneTeleportCursor _targetTeleport; ///< 대상이 순간이동하면 그 스텝의 속도를 세지 않는다
        PROPERTY( NoSave )
        vector<InteractionCandidate> _listCandidate; ///< 스텝마다 대상 후보를 모으는 버퍼(용량 재사용)
        PROPERTY( NoSave )
        vector<GameObject*> _listTagged; ///< 스텝마다 태그 색인의 답을 받는 버퍼(용량 재사용, `TagIndex::findObjectsWithTags`)
        PROPERTY( NoSave )
        vector<TurretShotTarget> _listShotTarget; ///< 날아가는 탄이 이번 스텝에 맞힐 대상(용량 재사용)
        PROPERTY( CustomSave )
        ProjectileSimulation _projectiles; ///< 날아가는 탄
        PROPERTY( RuntimeState )
        GameObjectHandle _previousTarget{}; ///< 지난 스텝의 대상(속도를 잴 때 같은 대상인지 본다)
        PROPERTY( NoSave )
        optional<bool> _restoredTeleport{}; ///< 상태가 실어 온 "안 읽은 순간이동" — 되돌린 뒤 첫 스텝이 커서 대신 읽는다
        PROPERTY( CustomSave, Meta = "Shape=None" )
        float3 _previousTargetPosition; ///< 지난 스텝의 대상 자리(상태는 `serializeState` 가 절대 자리로 싣는다)
    };
} // namespace sw
