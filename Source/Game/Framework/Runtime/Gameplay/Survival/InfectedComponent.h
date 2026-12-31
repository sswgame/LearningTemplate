/**
 * @file InfectedComponent.h
 * @brief 좀비 · 괴물 하나의 규칙입니다. 소리 · 모습을 따라 모이고, 바리케이드를 부수고, 닿으면 욕구 행동(물림)을 겁니다.
 * @details 괴물마다 다른 규칙은 데이터입니다: 보면 멈춤(우는 천사 · 리썰 컴퍼니의 코일 머리), 빛에 굳음(리틀 나이트메어), 청각만(눈먼 사냥꾼, 시야 거리 0),
 *          잡히면 직전 지점으로(`CheckpointRetryComponent`). 감각은 `AIPerception` 한 벌을 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct VFXEffectDef;

    /**
     * @class InfectedComponent
     * @brief 감각으로 사냥감을 쫓는 적 하나입니다. 틱은 시간만 재고, 판단과 남의 상태 고치기는 프레임 시스템이 `update` 로 합니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Threat", Tooltip = "A zombie or monster that follows noise and sight, breaks barricades and bites what it reaches" )
    class SW_GAME_API InfectedComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( InfectedComponent );

        explicit InfectedComponent( GameObject& owner );
        ~InfectedComponent() override = default;

        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        void onTick( TickContext& context ) override;
        void onWorldOriginShifted( const float3& delta ) override
        {
            _goal += delta;
            _climbTo += delta;
            _poolCenter += delta;
        }

        void onPostLoad() override;
        void onBeginPlay() override;

        /**
         * @brief @p center 에서 평면 거리 @p radius 안일 수 있는 감염체(꺼진 것은 뺀다)를 등록 순서로 @p outListKey 에 담습니다. 열쇠는 감염체 자신이고, 거리는 부르는 쪽이 지금 자리로 봅니다.
         */
        static void collectNear( const GameObjectManager& manager, const float3& center, float32 radius, vector<Component*>& outListKey );

        /**
         * @brief 감지 · 이동 · 공격 한 걸음입니다. 게임 스레드, 틱 밖(프레임 시스템 · 테스트).
         * @details 같은 오브젝트에 내비메시 에이전트(`NavMeshAgentComponent`, `SteerOnly`)가 있으면 벽을 돌아가고, 없으면 곧장 간다.
         */
        void update( GameObjectManager& manager );

        /**
         * @brief 체력을 @p amount, 다리를 @p legAmount 만큼 깎습니다(게임 스레드, 틱 밖). 이번에 죽었으면 메시를 숨기고, 터지는 종류면 반경 안의 몸에 폭발 행동을 겁니다.
         */
        void damage( GameObjectManager& manager, float32 amount, float32 legAmount );
        bool isDead() const { return _damageTaken >= _maxHealth; }
        /** @brief 아직 변하지 않은 몸(감염된 사람)이면 true 입니다. `_turnNeed` 수치가 0 이 되면 감염체로 일어납니다. */
        bool isDormant() const { return _turnNeed.empty() == false && _bTurned == SW_FALSE; }
        /** @brief 죽었거나 아직 변하지 않아 아무도 해치지 않으면 true 입니다. */
        bool isHarmless() const { return isDead() || isDormant(); }
        /** @brief 감각이 다른 것을 잡기 전까지 @p point 로 갑니다(습격의 거점). */
        void setGoal( const float3& point )
        {
            _goal     = point;
            _bHasGoal = SW_TRUE;
        }

        /** @brief @p watcher 가 @p watcherForward 를 볼 때 @p target 이 시야 반각 @p halfAngle 안이면 true 입니다(수평). */
        static bool isFacing( const float3& watcher, const float3& watcherForward, const float3& target, Radians halfAngle );

        /** @brief 쫓던 자리를 절대 자리로 싣습니다(저장한 때와 불러온 때의 월드 원점이 다를 수 있다). */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

    private:
        /** @brief `update` 의 감지 · 이동 · 공격입니다. 쫓아가는 중이면 true 이고, 아니면 `update` 가 내비메시 에이전트를 세웁니다. */
        bool advance( GameObjectManager& manager );
        /**
         * @brief 이번 걸음에 @p speed 로 @p goal 쪽으로 옮길 만큼입니다. 에이전트가 있으면 그 속도를, 없으면 곧은 방향을 씁니다.
         * @details 에이전트가 닿을 수 없는 자리면 그 자리를 잊고 0 입니다.
         */
        float3 updateStep( const float3& eye, const float3& goal, float32 speed );
        /** @brief 감각 기억에서 쫓을 자리를 고르고, 공격 거리 안에서 보이는 가장 가까운 대상을 돌려줍니다(없으면 nullptr). */
        GameObject* pickGoal( GameObjectManager& manager, const float3& eye );
        /** @brief 감지한 대상 가운데 나를 보고 있는 것이 있으면 true 입니다. */
        bool isWatched( const GameObjectManager& manager, const float3& eye ) const;
        /** @brief 변할 몸이면 수치가 다 떨어졌는지 보고 자극 원천의 팀을 옮깁니다. 아직 사람이면 false 입니다. */
        bool updateTurn();
        /** @brief `_spacing` 안의 다른 감염체에게서 밀려난 @p next 입니다. */
        float3 applySpacing( const GameObjectManager& manager, const float3& next );
        /** @brief `_lightRange` 안에서 눈에 보이는 가장 가까운 켜진 점 · 원뿔 조명 자리입니다. */
        optional<float3> findLight( const GameObjectManager& manager, const float3& eye ) const;
        /** @brief 다음 걸음이 서 있는 바리케이드에 막히면 기어오르기 시작하거나 치고 true 를 반환합니다. */
        bool attackBarrier( GameObjectManager& manager, const float3& position, const float3& next );
        /** @brief 기어오르는 중이면 벽 위에 머물다 시간이 다 되면 벽 너머에 내리고 true 를 반환합니다. */
        bool updateClimb( SceneComponent& scene );
        /** @brief 침을 뱉는 종류가 사거리 안의 대상을 보고 있으면 그 자리에서 (대기 시간이 끝났으면 산성 웅덩이를 깔고) true 를 반환합니다. */
        bool trySpit( GameObjectManager& manager, SceneComponent& scene, const float3& eye );
        /** @brief 깔아 둔 웅덩이를 1 초마다 그 안의 몸에 겁니다. 뱉은 쪽이 죽어도 남습니다. */
        void updatePool( GameObjectManager& manager );
        void bite( GameObject& victim );
        /** @brief 잡아 되돌려 보낸 뒤 `_bResetsOnCatch` 면 `_resetPosition` 으로 돌아갑니다. */
        void resetAfterCatch();
        /** @brief 보지도 듣지도 못했을 때 냄새(`_smellNeed` 가 가득 차 있지 않은 몸 — 피 흘리는 상처)를 따라갑니다. 물 수 있으면 그 오브젝트입니다. */
        GameObject* pickSmell( GameObjectManager& manager, const float3& eye );
        /** @brief @p from 에서 @p to 로 걸어 새로 밟은 함정의 피해를 받습니다. */
        void stepOnTrap( GameObjectManager& manager, const float3& from, const float3& to );
        /** @brief 살아 있는지에 맞춰 메시를 보이거나 숨기고, 죽은 몸을 군중에서 뺍니다(보이지 않는 몸을 산 무리가 돌아가지 않게). */
        void showState();
        /** @brief 같은 오브젝트의 절단 컴포넌트로 몸 영역 @p region 을 떨어뜨립니다. 빈 이름이면 아무것도 하지 않습니다. */
        void severRegion( const hashed_string& region );
        /** @brief 다리가 부서져 기어 오는 중이면 true 입니다(`_legHealth` 가 0 인 종류는 다리가 부서지지 않는다). */
        FUNCTION( TestCallable )
        bool isCrawling() const { return _legHealth > 0.0f && _legDamageTaken >= _legHealth; }

    private:
        PROPERTY( Category = "Senses", DisplayName = "Senses" )
        AIPerceptionSettings _senses{};
        PROPERTY( Category = "Senses", DisplayName = "Team", Min = 0, Max = 3 )
        uint8 _team{ 1 };
        PROPERTY( Category = "Rule", DisplayName = "Freeze When Watched", Min = 0, Max = 1 )
        uint8 _bFreezeWhenWatched{ SW_FALSE };
        PROPERTY( Category = "Attack", DisplayName = "Sends Back", Min = 0, Max = 1, Tooltip = "A caught victim restarts at its retry point" )
        uint8 _bSendsBack{ SW_FALSE };
        PROPERTY( Category = "Attack", DisplayName = "Resets On Catch", Min = 0, Max = 1, Tooltip = "After sending a victim back it returns to Reset Position, so a chase starts over" )
        uint8 _bResetsOnCatch{ SW_FALSE };
        PROPERTY( Category = "Move", DisplayName = "Move Speed", Min = 0.0 )
        float32 _moveSpeed{ 1.5f };
        PROPERTY( Category = "Rule", DisplayName = "Watch Half Angle", Min = 0.0, Max = 180.0, Meta = "Shape=None" )
        Radians _watchHalfAngle{ Radians::fromDegrees( 45.0f ) };
        PROPERTY( Category = "Rule", DisplayName = "Freeze Above Light", Min = 0.0, Tooltip = "Light exposure at or above which it cannot move or bite; 0 ignores light" )
        float32 _freezeLight{ 0.0f };
        PROPERTY( Category = "Senses", DisplayName = "Light Range", Min = 0.0, Units = m, Tooltip = "With nothing else to chase it walks to a lit lamp this close; 0 ignores lamps", Meta = "Shape=Sphere" )
        float32 _lightRange{ 0.0f };
        PROPERTY( Category = "Attack", DisplayName = "Attack Range", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _attackRange{ 1.2f };
        PROPERTY( Category = "Attack", DisplayName = "Attack Cooldown", Min = 0.1, Units = s )
        Duration _attackCooldownDuration{ Duration::fromSeconds( 2 ) };
        PROPERTY( Category = "Attack", DisplayName = "Bite Action", Tooltip = "Needs action applied to what it bites; empty for none" )
        hashed_string _biteAction{};
        PROPERTY( Category = "Attack", DisplayName = "Barrier Damage", Min = 0.0 )
        float32 _barrierDamage{ 10.0f };
        PROPERTY( Category = "Attack", DisplayName = "Reset Position", Units = m, Tooltip = "Scene position it returns to after a catch when Resets On Catch is on", Meta = "Shape=Point, ShapeOrigin=Scene" )
        float3 _resetPosition{};
        PROPERTY( Category = "Body", DisplayName = "Max Health", Min = 1.0 )
        float32 _maxHealth{ 100.0f };
        PROPERTY( Category = "Body", DisplayName = "Leg Health", Min = 0.0, Tooltip = "Damage the legs take before it only crawls; 0 means the legs cannot be broken" )
        float32 _legHealth{ 0.0f };
        PROPERTY( Category = "Body", DisplayName = "Crawl Speed Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _crawlSpeedRatio{ 0.25f };
        PROPERTY( Category = "Body", DisplayName = "Leg Region", Tooltip = "Body region severed when the legs break (needs a Skeletal Dismemberment); empty for none" )
        hashed_string _legRegion{};
        PROPERTY( Category = "Body", DisplayName = "Death Region", Tooltip = "Body region severed when it dies (needs a Skeletal Dismemberment); empty for none" )
        hashed_string _deathRegion{};
        PROPERTY( Category = "Move", DisplayName = "Charge Range", Min = 0.0, Units = m, Tooltip = "Runs faster while the goal is this close; 0 never charges", Meta = "Shape=Sphere" )
        float32 _chargeRange{ 0.0f };
        PROPERTY( Category = "Move", DisplayName = "Charge Speed Scale", Min = 1.0 )
        float32 _chargeSpeedScale{ 1.0f };
        PROPERTY( Category = "Attack", DisplayName = "Blast Radius", Min = 0.0, Units = m, Tooltip = "Explodes when it dies; 0 does not explode", Meta = "Shape=Sphere" )
        float32 _blastRadius{ 0.0f };
        PROPERTY( Category = "Attack", DisplayName = "Blast Action", Tooltip = "Needs action applied to everyone in the blast radius" )
        hashed_string _blastAction{};
        PROPERTY( Category = "Senses", DisplayName = "Smell Need", Tooltip = "Follows anyone whose need of this name is not full (bleeding); empty for no sense of smell" )
        hashed_string _smellNeed{};
        PROPERTY( Category = "Senses", DisplayName = "Smell Range", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _smellRange{ 0.0f };
        PROPERTY( Category = "Move", DisplayName = "Spacing", Min = 0.0, Units = m, Tooltip = "Keeps this far from other threats; 0 lets bodies overlap" )
        float32 _spacing{ 0.0f };
        PROPERTY( Category = "Move", DisplayName = "Climb Reach", Min = 0.0, Units = m, Tooltip = "Climbs walls up to this height plus the pile; 0 cannot climb", Meta = "Shape=None" )
        float32 _climbReach{ 0.0f };
        PROPERTY( Category = "Move", DisplayName = "Pile Step", Min = 0.0, Units = m, Tooltip = "Height this body adds to the pile at a wall it cannot climb yet" )
        float32 _pileStep{ 0.0f };
        PROPERTY( Category = "Move", DisplayName = "Climb Time", Min = 0.1, Units = s )
        Duration _climbDuration{ Duration::fromSeconds( 1 ) };
        PROPERTY( Category = "Rule", DisplayName = "Turn Need", Tooltip = "A person who rises as this threat once the need of this name runs out (infection); empty for a born threat" )
        hashed_string _turnNeed{};
        PROPERTY( Category = "Spit", DisplayName = "Spit Range", Min = 0.0, Units = m, Tooltip = "Spits an acid pool at a seen target this close; 0 does not spit", Meta = "Shape=Sphere" )
        float32 _spitRange{ 0.0f };
        PROPERTY( Category = "Spit", DisplayName = "Pool Radius", Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _poolRadius{ 2.0f };
        PROPERTY( Category = "Spit", DisplayName = "Pool Time", Min = 0.1, Units = s )
        Duration _poolDuration{ Duration::fromSeconds( 4 ) };
        PROPERTY( Category = "Spit", DisplayName = "Pool Action", Tooltip = "Needs action applied every second to everyone in the pool" )
        hashed_string _poolAction{};
        PROPERTY( Category = "Spit", DisplayName = "Pool Effect", Tooltip = "One-shot effect replayed at the pool; empty for none" )
        AssetRef<VFXEffectDef> _poolEffect;

        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _damageTaken{ 0.0f };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _legDamageTaken{ 0.0f };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bFrozen{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bHasGoal{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bOnPile{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bTurned{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _attackCount{ 0 };
        PROPERTY( CustomSave, Meta = "Shape=None" )
        float3 _goal{};
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _cooldownLeft{ 0.0f };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _climbLeft{ 0.0f };
        PROPERTY( CustomSave, Meta = "Shape=None" )
        float3 _climbTo{}; ///< 벽을 넘어 내릴 자리(기어오르는 중에만 뜻이 있다)
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _poolLeft{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _poolPulseLeft{ 0.0f };
        PROPERTY( CustomSave, Meta = "Shape=None" )
        float3 _poolCenter{}; ///< 웅덩이 자리(남아 있는 동안에만 뜻이 있다)
        PROPERTY( NoSave )
        float32 _frameTime{ 0.0f };
        PROPERTY( NoSave )
        AIPerception _perception; ///< 감각 기억(싣지 않는다)
        PROPERTY( NoSave )
        SlotHandle _spatialEntry{}; ///< 감염체 층의 항목
        PROPERTY( NoSave )
        vector<Component*> _listNearScratch{};
    };
} // namespace sw
