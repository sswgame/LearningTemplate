/**
 * @file ProjectileSimulation.h
 * @brief 단일 발사체 시뮬레이션입니다. 탄을 게임 오브젝트로 만들지 않고 값 목록 하나로 돌려 탄 수가 많아도 비용이 오르지 않고, 같은 입력이면 같은 결과를 냅니다(락스텝 · 롤백 · 서버 권위).
 * @details 운동(중력 · 저항 · 유도) · 사거리 · 수명 · 관통 · 튕김 · 반사(패리)를 여기서 한 벌로 다룬다. 무엇에 맞는지는 쓰는 쪽이 `IProjectileWorld::sweep` 으로 답하고,
 *          맞은 뒤의 반응(피해 · 다운 · 넉백 · 폭발 범위 · 아이템 효과)은 쓰는 쪽이 사건(`ProjectileEvent`)을 받아 한다 — 키트는 데이터와 반응만 가진다.
 *
 *          2D 는 평면 제약이다. 2D 키트(액션 플랫포머 · 액션 룸)와 평면 위를 도는 카트도 같은 3D 계산에 평면 법선(`setPlaneNormal`)을 준다. 언리얼 ProjectileMovement 의
 *          평면 제약(`bConstrainToPlane`)과 같은 길이다. 유니티 · Godot 는 2D 물리를 따로 두지만, 발사체 규칙(관통 · 튕김 · 유도)을 차원마다 두 벌로 쓰게 되므로 택하지 않았다(기억에 의존한 비교).
 *          결정성: 삼각함수는 `MathUtil` 이다. 중력은 쓰는 쪽이 값(가속의 크기)으로 넘긴다 — 물리 설정을 읽지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct PhysicsFieldSample;
    struct ResolvedShot;
    struct SurfaceContact;
    struct SurfaceReactionDef;

    class Archive;

    enum class SurfaceProjectileResult : uint8;

    /**
     * @brief 탄을 쏜 · 노리는 · 맞은 대상의 번호입니다(`ProjectileState::_owner` · `_target` · 꿰뚫은 목록, `ProjectileHit::_other`).
     * @details 값은 쓰는 쪽이 정하고(조종사 · 차 · 포탑 대상의 첨자, 아레나 유닛 번호) 시뮬레이션은 같은지만 본다. 편 번호(`_team`)와 섞어 넘기지 못하게 형식을 따로 둔다.
     *          없음은 모든 비트가 1 인 값이다. 첨자를 쓰는 쪽이 0 을 그대로 넣을 수 있고, 저장 바이트가 예전 int32 -1 과 같다(언리얼 `INDEX_NONE` 자리).
     */
    struct ProjectileTargetID
    {
        static constexpr uint32 kNoneValue = 0xFFFFFFFFu;

        uint32 _value{ kNoneValue };

        /** @brief 첨자 @p index 의 번호입니다. 음수면 없음입니다. */
        static constexpr ProjectileTargetID fromIndex( int32 index ) { return ProjectileTargetID{ index < 0 ? kNoneValue : static_cast<uint32>( index ) }; }
        /** @brief 고른 첨자 @p index 의 번호입니다. 비었으면 없음입니다(고르는 쪽이 `value_or( -1 )` 로 풀어 넘기지 않게 `optional` 을 그대로 받는다). */
        static ProjectileTargetID fromIndex( const optional<int32>& index ) { return index.has_value() ? fromIndex( *index ) : ProjectileTargetID{}; }
        constexpr bool            isValid() const { return _value != kNoneValue; }
        /** @brief 첨자로 되돌립니다. 없음이면 -1 입니다(쓰는 쪽의 첨자 검사가 받는 꼴). int32 를 넘는 값은 음수가 되어 첨자 검사에서 진다. */
        constexpr int32 toIndex() const { return isValid() ? static_cast<int32>( _value ) : constant::invalid_index::kInt32; }
        constexpr bool  operator==( const ProjectileTargetID& other ) const { return _value == other._value; }
        constexpr bool  operator!=( const ProjectileTargetID& other ) const { return _value != other._value; }
    };

    /**
     * @brief 날아가는 탄 하나입니다. 운동 값까지 들고 있어 정의를 다시 찾지 않고 상태만으로 다시 돕니다(세이브 · 롤백 · 리플레이).
     * @details `_owner` · `_team` · `_target` · `_payload` 와 맞힌 대상 목록은 쓰는 쪽의 번호다(조종사 · 차 · 편 · 슬롯). 시뮬레이션은 `_target` 을 유도 대상으로 넘기고 나머지는 사건에 실어 돌려준다.
     */
    struct SW_GAME_API ProjectileState
    {
        hashed_string _defID;         ///< 탄 정의 id(`ProjectileDef`, 카트 아이템). 정의를 쓰지 않는 쓰는 쪽은 비운다
        float3        _stuckLocal;    ///< 박힌 탄의 자리(맞은 물체 기준). 물체가 없으면 쓰지 않는다
        uint64        _stuckObject;   ///< 박힌 물체의 오브젝트 id(0 = 없음 — 맞은 자리에 남는다)
        float32       _fluidDrag;     ///< 잠긴 동안 받는 저항(1/s). 수면 반응(`Sink`)이 정한다
        float32       _density;       ///< 탄의 밀도(물 = 1). 부력이 뜨고 가라앉음을 정한다
        float32       _stuckAge;      ///< 박힌 뒤 지난 초
        Duration      _stuckLifetime; ///< 박혀 있는 시간(0 = 회수 · 개수 상한까지)
        float3        _position;
        float3        _previousPosition; ///< 지난 걸음의 위치. 이 선분으로 맞음을 판정해 빠른 탄이 얇은 벽을 건너뛰지 않는다
        float3        _velocity;
        float32       _damage;
        float32       _age;       ///< 쏜 뒤 지난 초. 걸음마다 deltaTime 을 더하는 누적기라 float 다
        float32       _travelled; ///< 날아간 거리(m)
        /// 0 = 없음. 쏠 때 정해 바뀌지 않는 수명이라 Duration 이다(언리얼 `AActor::InitialLifeSpan` 자리). 남은 수명을 따로 두지 않고 `_age` 와 견준다.
        Duration           _lifetime;
        float32            _range;       ///< 0 = 없음
        float32            _gravity;     ///< 아래(−Y) 가속(m/s²). 배율을 곱한 값이다
        float32            _drag;        ///< 초당 속도 감소 비율
        float32            _turnRate;    ///< 유도 각속도(라디안/초)
        float32            _radius;      ///< 맞음 반지름
        float32            _blastRadius; ///< 끝날 때 터지는 반지름(쓰는 쪽이 범위를 찾는다)
        float32            _restitution; ///< 튕길 때 남는 속도 비율
        uint32             _id;
        uint32             _payload; ///< 쓰는 쪽의 반응 데이터 번호(슬롯 · 정의 인덱스)
        ProjectileTargetID _owner;
        int32              _team;
        ProjectileTargetID _target;     ///< 유도 대상(없으면 무효)
        int32              _pierceLeft; ///< 남은 관통 수
        int32              _bounceLeft; ///< 남은 튕김 수
        /// 꿰뚫은 대상(겹침 없음). 쓰는 쪽의 `sweep` 은 `hasHit` 인 대상을 건너뛴다 — "방금 하나" 만 기억하면 겹친 두 대상을 번갈아 다시 맞힌다.
        /// 언리얼 GAS 타깃 데이터의 "이미 맞힌 액터" 목록(`TArray`)과 같은 자리 — 상한이 없어 관통 수가 커도 먼저 맞힌 것을 잊지 않는다. 꿰뚫지 않는 탄은 비어 있어 할당이 없다.
        vector<ProjectileTargetID> _listHitTarget;
        uint8                      _bAlive     : 1;
        uint8                      _bReflected : 1; ///< 되받아친 탄이다
        uint8                      _bStuck     : 1; ///< 박혀 있다(움직이지 않고 맞지 않는다)
        [[maybe_unused]] uint8     _reserved   : 5;

        ProjectileState();

        /**
         * @brief @p shot 을 @p origin 에서 @p direction(단위) 쪽으로 쏜 탄입니다. 중력은 @p gravity(가속의 크기, 아래로) × 탄의 중력 배율입니다.
         * @details 광선 탄(속도 0)은 날아가지 않으므로 쓰는 쪽이 광선으로 판정한다. 이 함수는 날아가는 탄에만 부른다.
         */
        [[nodiscard]] static ProjectileState launch( const ResolvedShot& shot, const float3& origin, const float3& direction, float32 gravity );

        float32 getSpeed() const { return _velocity.getLength(); }
        /** @brief @p other 를 이미 꿰뚫었습니다(튕기거나 되받아치면 잊는다). */
        bool hasHit( ProjectileTargetID other ) const;
        /** @brief @p other 를 꿰뚫은 대상으로 기억합니다. */
        void rememberHit( ProjectileTargetID other );
        /** @brief 꿰뚫은 대상을 모두 잊습니다(방향이 바뀐 탄은 같은 대상을 다시 맞힐 수 있다). */
        void clearHits();
        /** @brief 탄을 되받아칩니다(패리 · 반사막). 속도는 반대로 @p speedScale 배, 피해는 @p damageScale 배가 되고 편이 @p team 이 됩니다. */
        void deflect( int32 team, float32 speedScale, float32 damageScale );
    };

    /** @brief 맞은 것의 종류입니다. */
    ENUM()
    enum class ProjectileHitType : uint8
    {
        Target = 0, ///< 쓰는 쪽의 대상(조종사 · 차 · 적). `_other` 가 그 번호다
        Surface,    ///< 벽 · 바닥 · 판 밖. 튕길 수 있다
    };

    /**
     * @brief `IProjectileWorld::sweep` 의 답입니다.
     * @details 법선은 기본이 0 이다 — 답하는 쪽이 채우지 않은 법선을 위(+Y)로 여기면 벽에서 튕긴 탄이 위아래로 뒤집히고 맞음 데칼이 바닥처럼 눕는다.
     *          0 이면 튕기지 않고 오류를 남기며 끝난다(`Projectile.BounceNormalMissing`).
     */
    struct ProjectileHit
    {
        float3             _position{};
        float3             _normal{};   ///< 맞은 면의 바깥 법선(단위). 튕김 · 맞음 데칼이 쓴다. 대상이면 그 몸의 면, 판 밖이면 넘은 경계의 안쪽
        hashed_string      _surface{};  ///< 표면 이름(맞음 표를 찾는다). 비어도 된다
        uint64             _objectID{}; ///< 맞은 게임 오브젝트 id(0 = 없음). 박힌 탄이 따라간다
        ProjectileTargetID _other{};
        ProjectileHitType  _type{ ProjectileHitType::Target };
        bool               _bWater{ false }; ///< 수면이다. 반응이 결과를 정하지 않으면 탄은 그대로 지나간다

        /** @brief 가운데 @p center 인 구 · 원 몸을 @p travel 쪽으로 가던 탄이 @p point 에서 맞았을 때의 바깥 법선입니다. 점이 가운데이면 몸을 정면으로 지난 것이라 탄이 온 쪽입니다. */
        static float3 makeBodyNormal( const float3& point, const float3& center, const float3& travel )
        {
            constexpr float32 kTinySquared = 1.0e-10f;
            const float3      outward      = point - center;
            if ( outward.getLengthSquared() > kTinySquared )
                return float3{ outward }.normalized();
            return travel.getLengthSquared() > kTinySquared ? float3{ travel }.normalized() * -1.0f : float3{};
        }
    };

    /** @brief 걸음 하나에서 탄에 생긴 일입니다. `_projectile` 은 그 순간의 탄(맞은 뒤의 위치 · 남은 관통 수)입니다. */
    struct ProjectileEvent
    {
        ENUM()
        enum class Type : uint8
        {
            Hit = 0, ///< 맞았다(`_hit`). `_projectile._bAlive` 가 거짓이면 여기서 끝났다
            Bounced, ///< 표면에서 튕겼다
            Expired, ///< 사거리 · 수명이 다했다
        };
        ProjectileState _projectile{};
        ProjectileHit   _hit{};
        /// 맞음 · 튕김에 쓴 반응 줄(소리 · 효과를 여기서 고른다). 표를 쥔 동안만 유효하다 — 사건을 받는 자리에서 바로 쓴다
        const SurfaceReactionDef* _pReaction{ nullptr };
        SurfaceProjectileResult   _result{}; ///< 반응 줄이 정한 결과(줄이 없으면 Default)
        Type                      _type{ Type::Hit };
    };

    /**
     * @class IProjectileWorld
     * @brief 탄이 묻는 세계입니다. 쓰는 쪽이 자기 대상과 지형으로 답합니다. 걸음 안에서 세계를 바꾸지 않습니다(답은 사건으로 받아 걸음 뒤에 반응한다).
     */
    class IProjectileWorld
    {
    public:
        virtual ~IProjectileWorld() = default;
        /** @brief @p projectile 의 유도 대상(`_target`)의 겨눌 점입니다. 대상이 없거나 맞힐 수 없으면 false 입니다(그 걸음은 곧게 간다). 기본은 유도하지 않는 세계입니다. */
        virtual bool tryGetTargetPoint( const ProjectileState& /*projectile*/, float3& /*outPoint*/ ) const { return false; }
        /** @brief @p from → @p to 선분에서 가장 먼저 닿는 것입니다. `hasHit` 인 대상과 쏜 쪽은 쓰는 쪽의 규칙대로 건너뜁니다. 닿은 것이 없으면 false 입니다. */
        virtual bool sweep( const ProjectileState& projectile, const float3& from, const float3& to, ProjectileHit& outHit ) const = 0;
        /** @brief 맞음 @p hit 의 표면 반응 줄(`ProjectileHit` 사건, 탄 태그 조건)입니다. 기본은 표면 반응이 없는 세계입니다. */
        virtual const SurfaceReactionDef* findSurfaceReaction( const ProjectileState& /*projectile*/, const ProjectileHit& /*hit*/, const SurfaceContact& /*contact*/ ) const
        {
            return nullptr;
        }
        /** @brief @p position 의 물리 필드(물 · 바람 · 저중력)입니다. 없으면 false 입니다. */
        virtual bool trySampleField( const float3& /*position*/, PhysicsFieldSample& /*outSample*/ ) const { return false; }
        /** @brief 오브젝트 @p objectID 의 월드 행렬입니다. 없어진 오브젝트면 false 입니다(박힌 탄도 사라진다). */
        virtual bool tryGetAnchorTransform( uint64 /*objectID*/, float4x4& /*outWorld*/ ) const { return false; }
    };

    /**
     * @class ProjectileSimulation
     * @brief 탄 목록과 걸음입니다. 걸음 순서는 수명 → 유도 → 저항 → 중력 → 평면 제약 → 사거리로 자른 선분 → 맞음(관통 · 튕김) → 사거리 끝입니다.
     * @details 관통하면 같은 걸음의 남은 선분을 다시 `sweep` 해 한 걸음에 지나는 대상을 모두 가까운 순서로 맞힌다(사건도 그 순서다). 튕기면 방향이 바뀌므로 그 걸음은 거기서 끝나고
     *          남은 길은 다음 걸음에 간다. 다시 묻는 선분은 맞은 자리에서 시작하고 `hasHit` 이 이미 꿰뚫은 대상을 모두 건너뛰게 한다(겹친 대상도 하나씩 한 번).
     */
    REFLECT( DevReflect )
    class SW_GAME_API ProjectileSimulation
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief 상태 바이트(`serializeState`)에서 탄 한 줄의 칸 자리입니다. 줄 끝(깃발 다음)에서 잰 거리이고, 정의 이름은 길이(4) 뒤 글자라 줄 앞에 놓인다.
         * @details 깨진 바이트를 만드는 테스트가 손으로 세지 않고 이 값을 쓴다 — 칸을 더하면 여기 한 곳만 고친다(손으로 센 세 테스트가 칸을 더한 뒤 함께 낡았다).
         */
        static constexpr size_t kStateOffsetFlags       = 1;
        static constexpr size_t kStateOffsetBounceLeft  = 5;
        static constexpr size_t kStateOffsetPierceLeft  = 9;
        static constexpr size_t kStateOffsetHitCount    = 13; ///< 꿰뚫은 대상 수(4). 아래 자리는 꿰뚫은 대상이 없는 탄의 것이다(하나마다 4 바이트 앞으로 밀린다)
        static constexpr size_t kStateOffsetTarget      = 17;
        static constexpr size_t kStateOffsetTeam        = 21;
        static constexpr size_t kStateOffsetOwner       = 25;
        static constexpr size_t kStateOffsetPayload     = 29;
        static constexpr size_t kStateOffsetID          = 33;
        static constexpr size_t kStateOffsetRestitution = 37;
        static constexpr size_t kStateOffsetRadius      = 45;
        static constexpr size_t kStateOffsetRange       = 61;
        static constexpr size_t kStateOffsetLifetime    = 69; ///< 나노초 int64(8)
        static constexpr size_t kStateOffsetDamage      = 81;
        static constexpr size_t kStateOffsetVelocity    = 93;
        static constexpr size_t kStateOffsetPosition    = 105;
        static constexpr size_t kStateOffsetNameLength  = 149; ///< 이름 글자를 뺀 한 줄의 바이트 수이기도 하다(꿰뚫은 대상이 없을 때)

        ProjectileSimulation();

        /**
         * @brief @p projectile 을 지금 쏘면 처음 맞는 자리입니다(낙차 · 바람을 함께 푼다). 관통 · 튕김은 따지지 않고, @p horizon 안에 맞는 것이 없으면 없습니다.
         * @param step 걸음 길이. 실제 탄과 같은 값을 줘야 같은 자리가 나온다.
         */
        [[nodiscard]] static optional<float3> predictImpact( const ProjectileState& projectile, Duration step, Duration horizon, const IProjectileWorld& world );

        /** @brief 탄이 머무는 평면의 법선입니다(2D · 지면 위). 0 벡터면 제약이 없습니다. 상태가 아니라 설정이라 저장하지 않습니다. */
        void setPlaneNormal( const float3& normal );
        /** @brief 탄을 넣고 id 를 돌려줍니다. 살아 있는 탄으로 넣습니다. */
        uint32 spawn( const ProjectileState& projectile );
        /**
         * @brief 한 걸음 진행하고 끝난 탄을 목록에서 뺍니다.
         * @return 이번 걸음에 생긴 일입니다. 버퍼는 시뮬레이션이 들고 다음 `step` 까지 유효합니다 — 걸음마다 쓰는 쪽이 칸을 두고 비우던 것을 한 곳으로 모았다. 쓰지 않으면 받지 않아도 된다.
         */
        const vector<ProjectileEvent>& step( float32 deltaTime, const IProjectileWorld& world );
        /** @brief @p center 에서 @p radius 안의 박힌 탄을 거둬 @p outListProjectile 에 담고 뺍니다(회수). 거둔 수를 돌려줍니다. */
        uint32 takeStuck( const float3& center, float32 radius, vector<ProjectileState>& outListProjectile );
        /** @brief `takeStuck` 의 짝 — 날아가는(박히지 않은) 탄을 많아야 @p maxCount 개 거둡니다(붙잡기). */
        uint32 takeFlying( const float3& center, float32 radius, uint32 maxCount, vector<ProjectileState>& outListProjectile );
        /** @brief 날아가는 탄을 모두 @p delta 만큼 옮깁니다 — 월드 원점이 옮겨질 때 씬 자리로 도는 쪽이 부른다(`Component::onWorldOriginShifted`). */
        void applyWorldOffset( const float3& delta );
        /** @brief 쓰는 쪽이 끝낸 탄(`_bAlive` 거짓)을 뺍니다. */
        void removeDead();
        /** @brief 모든 탄을 지웁니다. id 는 이어서 셉니다(지운 탄과 새 탄이 겹치지 않게). */
        void clear();

        const vector<ProjectileState>& getProjectiles() const { return _listProjectile; }
        /** @brief 쓰는 쪽이 탄을 고칩니다(유도 대상 바꾸기 · 반사 · 맞아서 끝내기). 끝낸 탄은 `removeDead` 나 다음 `step` 이 뺍니다. */
        vector<ProjectileState>& getMutableProjectiles() { return _listProjectile; }

        /**
         * @brief 다음 id 와 살아 있는 탄을 씁니다. 평면 법선은 설정이라 싣지 않습니다.
         *        `writeState` 의 바이트로 탄을 바꿉니다. 깨진 바이트 · 범위 밖 값(음수 수명 · 거리, 0..1 밖의 반발, 다음 id 이상의 id, 유한하지 않은 값)이면 false 이고 그대로입니다.
         *        쓰는 쪽 번호(쏜 쪽 · 대상 · 반응 번호)의 범위는 쓰는 쪽이 읽은 뒤 본다.
         */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 박힌 탄이 @p maxStuck 개를 넘으면 가장 오래 박힌 것부터 없애고 `Expired` 를 냅니다. */
        void limitStuck( uint32 maxStuck );

    private:
        vector<ProjectileState> _listProjectile;
        vector<ProjectileEvent> _listEventScratch; ///< 이번 걸음의 사건(`step`). 상태가 아니라 저장하지 않는다
        float3                  _planeNormal;
        PROPERTY( NoSave )
        IDAllocator<uint32> _projectileIDAllocator;
    };
} // namespace sw
