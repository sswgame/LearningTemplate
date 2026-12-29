#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/ObjectIDRemap.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ResolvedShot.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestProjectile )

// ProjectileTest — 무기 · 탄 · 수정자 조합이 결과를 바꾸는지(받음 조건 · 합치는 순서 · 맞음 표 · 맞음 동작)와 단일 발사체 시뮬레이션의 규칙(관통 · 튕김 · 유도 · 사거리 · 수명 · 평면 · 상태 왕복). nogpu.

using namespace sw;

namespace
{
    /** @struct ProjectileSimulationTestAccess @brief `ProjectileSimulation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ProjectileSimulationTestAccess
    {
        static constexpr const utf8* kProjectileIDAllocatorField = "_projectileIDAllocator";

        static uint32 getNextID( const ProjectileSimulation& self ) { return test::ReflectedFieldRead::readReference<IDAllocator<uint32>>( self, kProjectileIDAllocatorField ).getNextValue(); }
    };

    constexpr float32 kProjectileTolerance = MathUtil::kCoarseEpsilon;

    // 동작 글(`flag.add(x, 1)`)에 `)"` 가 들어 있어 원시 문자열의 구분자를 둔다.
    constexpr const utf8* kProjectileXML = R"xml(<ProjectileCatalog>
  <Projectile id="rifle_round" tags="Ammo.Rifle" damage="10" speed="0" range="90"/>
  <Projectile id="incendiary" tags="Ammo.Rifle,Ammo.Incendiary" damage="8" speed="0" range="90">
    <OnHit when="tag(Armor.Heavy)" call="flag.add(armorBurns, 1)"/>
    <OnHit call="flag.add(burns, 1)"/>
  </Projectile>
  <Projectile id="shell" tags="Ammo.Shell" damage="60" speed="40" range="200"/>
</ProjectileCatalog>)xml";

    /** @brief x 축 위의 점 대상 몇 개와 x = `_wallX` 의 벽입니다. 대상 번호는 목록 인덱스입니다. */
    class LineWorld : public IProjectileWorld
    {
    public:
        vector<float3> _listTarget{};
        float32        _wallX{ 1000.0f };
        float32        _hitRadius{ 0.5f };
        bool           _bWallNormal{ true }; ///< 거짓이면 벽이 법선을 채우지 않는다(법선을 빠뜨린 세계)

        bool tryGetTargetPoint( const ProjectileState& projectile, float3& outPoint ) const override
        {
            if ( projectile._target.isValid() == false || projectile._target._value >= _listTarget.size() )
                return false;
            outPoint = _listTarget[projectile._target._value];
            return true;
        }

        bool sweep( const ProjectileState& projectile, const float3& from, const float3& to, ProjectileHit& outHit ) const override
        {
            const float3  segment = to - from;
            const float32 length  = segment.getLength();
            float32       best    = length;
            bool          bHit    = false;
            for ( size_t index = 0; index < _listTarget.size(); ++index )
            {
                if ( projectile.hasHit( ProjectileTargetID{ static_cast<uint32>( index ) } ) || length <= 0.0f )
                    continue;
                // 선분에서 대상에 가장 가까운 점까지의 거리로 본다(시험용 단순 판정).
                const float3  direction = segment / length;
                const float32 along     = MathUtil::clamp( ( _listTarget[index] - from ).dot( direction ), 0.0f, length );
                const float3  closest   = from + direction * along;
                if ( float3::getDistance( closest, _listTarget[index] ) <= _hitRadius && along <= best )
                {
                    best             = along;
                    outHit._position = closest;
                    outHit._normal   = ProjectileHit::makeBodyNormal( closest, _listTarget[index], direction );
                    outHit._other    = ProjectileTargetID{ static_cast<uint32>( index ) };
                    outHit._type     = ProjectileHitType::Target;
                    bHit             = true;
                }
            }
            const bool bCrossesWall = to._x >= _wallX && from._x < _wallX;
            if ( bHit == false && bCrossesWall )
            {
                const float32 ratio = ( _wallX - from._x ) / ( to._x - from._x );
                outHit._position    = from + segment * ratio;
                outHit._normal      = _bWallNormal ? float3{ -1.0f, 0.0f, 0.0f } : float3{};
                outHit._surface     = hashed_string( "Wall" );
                outHit._type        = ProjectileHitType::Surface;
                bHit                = true;
            }
            return bHit;
        }
    };

    struct ProjectileTestUtil
    {
        static WeaponDef makeRifle( const utf8* pAccepts )
        {
            WeaponDef rifle;
            rifle._id           = hashed_string( "rifle" );
            rifle._projectileID = CatalogKey<ProjectileDef>( hashed_string( "rifle_round" ) );
            rifle._accepts      = pAccepts;
            return rifle;
        }

        static ProjectileState makeBullet( float32 speed )
        {
            ProjectileState bullet;
            bullet._velocity = float3{ speed, 0.0f, 0.0f };
            bullet._damage   = 1.0f;
            return bullet;
        }

        /** @brief 한 걸음의 사건을 @p inoutListEvent 뒤에 모읍니다. 여러 걸음을 한 번에 세는 테스트가 씁니다. */
        static void stepCollect( ProjectileSimulation& simulation, float32 deltaTime, const IProjectileWorld& world, vector<ProjectileEvent>& inoutListEvent )
        {
            const vector<ProjectileEvent>& listStep = simulation.step( deltaTime, world );
            inoutListEvent.insert( inoutListEvent.end(), listStep.begin(), listStep.end() );
        }

        static int32 countOfType( const vector<ProjectileEvent>& listEvent, ProjectileEvent::Type type )
        {
            int32 count = 0;
            for ( const ProjectileEvent& event : listEvent )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }
    };
    using Util = ProjectileTestUtil;

    /** @brief x = `_wallX` 에 벽(두께 `_thickness`) 또는 수면이 있고, 반응 줄은 `_type` 가 고르는 세계입니다. y < 0 은 물속입니다. */
    class ReactionWorld : public IProjectileWorld
    {
    public:
        SurfaceTypeDef _type{};
        TagContainer   _shotTags{};
        float3         _anchorPosition{ 1.0f, 0.0f, 0.0f };
        float32        _wallX{ 1.0f };
        float32        _thickness{ 0.0f };
        bool           _bWater{ false };
        bool           _bAnchor{ true };

        SurfaceReactionDef& addRow( SurfaceProjectileResult result )
        {
            SurfaceReactionDef row;
            row._event   = SurfaceEvent::ProjectileHit;
            row._result = result;
            _type._listReaction.push_back( row );
            return _type._listReaction.back();
        }

        bool sweep( const ProjectileState& /*projectile*/, const float3& from, const float3& to, ProjectileHit& outHit ) const override
        {
            const bool bInside = _wallX <= from._x && from._x < _wallX + _thickness;
            const bool bCross  = from._x < _wallX && to._x >= _wallX;
            if ( bInside == false && bCross == false )
                return false;
            outHit._position = bInside ? from : from + ( to - from ) * ( ( _wallX - from._x ) / ( to._x - from._x ) );
            outHit._normal   = float3{ -1.0f, 0.0f, 0.0f };
            outHit._type     = ProjectileHitType::Surface;
            outHit._objectID = 5;
            outHit._bWater  = _bWater;
            return true;
        }

        const SurfaceReactionDef* findSurfaceReaction( const ProjectileState& /*projectile*/, const ProjectileHit& /*hit*/, const SurfaceContact& contact ) const override
        {
            return _type.findReaction( SurfaceEvent::ProjectileHit, false, _shotTags, contact );
        }

        bool trySampleField( const float3& position, PhysicsFieldSample& outSample ) const override
        {
            if ( position._y >= 0.0f )
                return false;
            outSample               = PhysicsFieldSample{};
            outSample._fluidDensity = 1.0f;
            outSample._immersion    = 1.0f;
            return true;
        }

        bool tryGetAnchorTransform( uint64 /*objectID*/, float4x4& outWorld ) const override
        {
            outWorld = float4x4::makeTranslation( _anchorPosition );
            return _bAnchor;
        }
    };

    /** @brief 화살 @p count 개를 쏘고 벽에 박힌 것들의 id 를 반환합니다. */
    vector<uint32> collectStuckIDs( const ReactionWorld& world, uint32 count )
    {
        ProjectileSimulation simulation;
        for ( uint32 index = 0; index < count; ++index )
        {
            (void)simulation.spawn( Util::makeBullet( 30.0f ) );
        }
        for ( int32 step = 0; step < 5; ++step )
        {
            (void)simulation.step( 1.0f / 60.0f, world );
        }
        vector<uint32> listID;
        for ( const ProjectileState& projectile : simulation.getProjectiles() )
        {
            if ( projectile._bStuck == SW_TRUE )
                listID.push_back( projectile._id );
        }
        return listID;
    }
} // namespace

/** @brief [ProjectileTest] 같은 무기에 다른 탄을 넣으면 피해 · 탄속 · 사거리가 탄을 따른다(조합이 결과를 바꾼다) */
SW_TEST_CASE( ProjectileTest, ProjectileDecidesTheShot )
{
    test::TestRunner::declareTestFlags( { "armorBurns", "burns" } ); // 맞음 동작이 쓰는 플래그
    ProjectileCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kProjectileXML, "test" ) );
    WeaponDef rifle = Util::makeRifle( "" );
    SW_REQUIRE_TRUE( rifle.compileAccepts( "test" ) );

    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( rifle, *catalog.find( hashed_string( "rifle_round" ) ), 0, WorldSeed::makeFixed( 1u ) ) );
    SW_EXPECT_NEAR( 10.0f, state.getShot()._damage, kProjectileTolerance );
    SW_EXPECT_TRUE( state.getShot().isHitscan() );

    SW_REQUIRE_TRUE( state.loadProjectile( *catalog.find( hashed_string( "shell" ) ) ) );
    SW_EXPECT_NEAR( 60.0f, state.getShot()._damage, kProjectileTolerance );
    SW_EXPECT_NEAR( 40.0f, state.getShot()._speed, kProjectileTolerance );
    SW_EXPECT_NEAR( 200.0f, state.getShot()._range, kProjectileTolerance );
    SW_EXPECT_FALSE( state.getShot().isHitscan() );
}

/** @brief [ProjectileTest] 받음 조건은 탄 태그에 대한 식이다 — 소총탄 · 소이탄은 받고 포탄은 거절한다(거절하면 조합이 그대로다) */
SW_TEST_CASE( ProjectileTest, AcceptsIsATagCondition )
{
    test::TestRunner::declareTestFlags( { "armorBurns", "burns" } ); // 맞음 동작이 쓰는 플래그
    ProjectileCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kProjectileXML, "test" ) );
    WeaponDef rifle = Util::makeRifle( "tag(Ammo.Rifle)" );
    SW_REQUIRE_TRUE( rifle.compileAccepts( "test" ) );
    SW_EXPECT_TRUE( rifle.canAccept( *catalog.find( hashed_string( "rifle_round" ) ) ) );
    SW_EXPECT_TRUE( rifle.canAccept( *catalog.find( hashed_string( "incendiary" ) ) ) );
    SW_EXPECT_FALSE( rifle.canAccept( *catalog.find( hashed_string( "shell" ) ) ) );

    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( rifle, *catalog.find( hashed_string( "rifle_round" ) ), 0, WorldSeed::makeFixed( 1u ) ) );
    SW_EXPECT_LOG( "Weapon.RefusedProjectile" );
    SW_EXPECT_FALSE( state.loadProjectile( *catalog.find( hashed_string( "shell" ) ) ) );
    SW_EXPECT_TRUE( state.getShot()._id == hashed_string( "rifle_round" ) );

    WeaponDef broken = Util::makeRifle( "tag(Ammo.Rifle) &&" );
    SW_EXPECT_LOG( "ConditionExpr.Invalid" );
    SW_EXPECT_FALSE( broken.compileAccepts( "test" ) );
}

/** @brief [ProjectileTest] 합치는 순서는 탄 → 무기 → 부착물 한 벌이다 — 곱과 합의 순서가 바뀌면 값이 다르다. 음수로 내려간 값은 0 에서 멈춘다 */
SW_TEST_CASE( ProjectileTest, ModifiersApplyProjectileThenWeaponThenAttachment )
{
    ProjectileDef round;
    round._id     = hashed_string( "round" );
    round._damage = 10.0f;
    ShotModifierDef weaponScale;
    weaponScale._field = ShotField::Damage;
    weaponScale._op    = ShotModifierOp::Multiply;
    weaponScale._value = 1.5f;
    ShotModifierDef attachmentAdd;
    attachmentAdd._field = ShotField::Damage;
    attachmentAdd._op    = ShotModifierOp::Add;
    attachmentAdd._value = 5.0f;
    SW_EXPECT_NEAR( 20.0f, ResolvedShot::resolve( round, { weaponScale }, { attachmentAdd } )._damage, kProjectileTolerance ); // (10 × 1.5) + 5
    SW_EXPECT_NEAR( 22.5f, ResolvedShot::resolve( round, { attachmentAdd }, { weaponScale } )._damage, kProjectileTolerance ); // (10 + 5) × 1.5

    ShotModifierDef pierce;
    pierce._field = ShotField::Pierce;
    pierce._op    = ShotModifierOp::Add;
    pierce._value = 2.0f;
    ShotModifierDef negative;
    negative._field         = ShotField::Damage;
    negative._op            = ShotModifierOp::Add;
    negative._value         = -100.0f;
    const ResolvedShot shot = ResolvedShot::resolve( round, {}, { pierce, negative } );
    SW_EXPECT_EQUAL( 2, shot._pierceCount );
    SW_EXPECT_NEAR( 0.0f, shot._damage, kProjectileTolerance );

    // 겹겹이 곱한 정수 칸은 int32 끝에서 멈춘다 — 범위 밖 실수를 정수로 바꾸지 않는다.
    ShotModifierDef huge;
    huge._field             = ShotField::Bounce;
    huge._op                = ShotModifierOp::Add;
    huge._value             = 1.0e12f;
    const ResolvedShot many = ResolvedShot::resolve( round, {}, { huge } );
    SW_EXPECT_EQUAL( MathUtil::kMaxInt32, many._bounceCount );
}

/** @brief [ProjectileTest] 맞음 동작은 맞은 쪽 문맥으로 부른다 — 조건이 맞는 줄만 동작한다 */
SW_TEST_CASE( ProjectileTest, HitActionsUseTheTargetContext )
{
    test::TestRunner::declareTestFlags( { "armorBurns", "burns" } ); // 맞음 동작이 쓰는 플래그
    ProjectileCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kProjectileXML, "test" ) );
    const ResolvedShot shot = ResolvedShot::resolve( *catalog.find( hashed_string( "incendiary" ) ), {}, {} );
    SW_REQUIRE_EQUAL( size_t( 2 ), shot._listHitAction.size() );

    GameFlags     flags;
    TagContainer  plainTarget;
    TagContainer  armoredTarget;
    ActionContext context;
    armoredTarget.addTag( "Armor.Heavy"_tag );
    context._world.set<GameFlagsWriteContextKey>( &flags );
    context._world.set<SubjectTagsSlot>( &plainTarget );
    ProjectileDef::runHitActions( shot._listHitAction, context );
    context._world.set<SubjectTagsSlot>( &armoredTarget );
    ProjectileDef::runHitActions( shot._listHitAction, context );
    SW_EXPECT_EQUAL( 2, flags.getFlag( sw::test::TestRunner::declareTestFlag( "burns" ) ) );
    SW_EXPECT_EQUAL( 1, flags.getFlag( sw::test::TestRunner::declareTestFlag( "armorBurns" ) ) );
}

/** @brief [ProjectileTest] 예상 탄착은 낙차를 풀어 처음 맞는 자리를 준다(관통탄도 첫 대상에서 멎는다). 내다보는 시간 안에 닿는 것이 없으면 없다 */
SW_TEST_CASE( ProjectileTest, ImpactIsPredictedWithDrop )
{
    LineWorld world;
    world._wallX           = 10.0f;
    ProjectileState bullet = Util::makeBullet( 20.0f );
    bullet._gravity        = 10.0f;
    bullet._pierceLeft     = 1;

    const Duration         step   = Duration::fromSeconds( 1.0 / 60.0 );
    const optional<float3> impact = ProjectileSimulation::predictImpact( bullet, step, Duration::fromSeconds( 1.0 ), world );
    SW_REQUIRE_TRUE( impact.has_value() );
    SW_EXPECT_NEAR( 10.0f, impact.value()._x, kProjectileTolerance );
    SW_EXPECT_TRUE( impact.value()._y < -1.0f ); // 0.5 초 비행에 약 1.3 m 떨어진다
    SW_EXPECT_FALSE( ProjectileSimulation::predictImpact( bullet, step, Duration::fromMilliseconds( 100 ), world ).has_value() );
}

/** @brief [ProjectileTest] 관통 수가 남으면 첫 대상을 지나 다음 대상에서 끝난다. 같은 대상은 다시 맞지 않는다 */
SW_TEST_CASE( ProjectileTest, PierceHitsTheNextTarget )
{
    LineWorld world;
    world._listTarget = {
        float3{2.0f, 0.0f, 0.0f},
        float3{6.0f, 0.0f, 0.0f}
    };
    ProjectileSimulation simulation;
    ProjectileState      bullet = Util::makeBullet( 60.0f );
    bullet._pierceLeft          = 1;
    (void)simulation.spawn( bullet ); // id 는 쓰지 않는다

    vector<ProjectileEvent> listEvent;
    for ( int32 step = 0; step < 10 && simulation.getProjectiles().empty() == false; ++step )
    {
        Util::stepCollect( simulation, 1.0f / 60.0f, world, listEvent );
    }
    SW_REQUIRE_EQUAL( 2, Util::countOfType( listEvent, ProjectileEvent::Type::Hit ) );
    SW_EXPECT_EQUAL( 0u, listEvent[0]._hit._other._value );
    SW_EXPECT_TRUE( listEvent[0]._projectile._bAlive == SW_TRUE );
    SW_EXPECT_EQUAL( 1u, listEvent[1]._hit._other._value );
    SW_EXPECT_TRUE( listEvent[1]._projectile._bAlive == SW_FALSE );
    SW_EXPECT_TRUE( simulation.getProjectiles().empty() );
}

/** @brief [ProjectileTest] 한 걸음에 여럿을 지나는 빠른 관통탄은 그 걸음에서 모두를 가까운 순서로 맞힌다(남은 선분을 다시 묻는다). 관통 수를 다 쓰면 그 대상에서 끝난다 */
SW_TEST_CASE( ProjectileTest, FastPierceHitsEveryTargetInOneStep )
{
    LineWorld world;
    world._listTarget = {
        float3{4.0f, 0.0f, 0.0f},
        float3{2.0f, 0.0f, 0.0f},
        float3{6.0f, 0.0f, 0.0f},
        float3{8.0f, 0.0f, 0.0f}
    };
    ProjectileSimulation simulation;
    ProjectileState      bullet = Util::makeBullet( 600.0f ); // 한 걸음(1/60 초)에 10 m — 네 대상을 모두 지난다
    bullet._pierceLeft          = 2;
    (void)simulation.spawn( bullet );

    const vector<ProjectileEvent>& listEvent = simulation.step( 1.0f / 60.0f, world );
    SW_REQUIRE_EQUAL( size_t( 3 ), listEvent.size() );
    SW_EXPECT_EQUAL( 1u, listEvent[0]._hit._other._value ); // x = 2
    SW_EXPECT_EQUAL( 0u, listEvent[1]._hit._other._value ); // x = 4
    SW_EXPECT_EQUAL( 2u, listEvent[2]._hit._other._value ); // x = 6 — 관통 둘을 다 써 여기서 끝난다
    SW_EXPECT_TRUE( listEvent[0]._projectile._bAlive == SW_TRUE );
    SW_EXPECT_TRUE( listEvent[1]._projectile._bAlive == SW_TRUE );
    SW_EXPECT_TRUE( listEvent[2]._projectile._bAlive == SW_FALSE );
    SW_EXPECT_EQUAL( 0, listEvent[2]._projectile._pierceLeft );
    SW_EXPECT_NEAR( 6.0f, listEvent[2]._projectile._travelled, kProjectileTolerance );
    SW_EXPECT_TRUE( simulation.getProjectiles().empty() );
}

/** @brief [ProjectileTest] 겹친 두 대상을 지나는 관통탄은 둘을 한 번씩만 맞힌다 — "방금 맞힌 하나" 만 기억하면 맞은 자리가 두 대상 안이라 번갈아 다시 맞혀 관통 수를 다 쓴다(G-10) */
SW_TEST_CASE( ProjectileTest, PierceHitsOverlappingTargetsOnceEach )
{
    LineWorld world;
    world._listTarget = {
        float3{5.0f, 0.0f, 0.0f},
        float3{5.3f, 0.0f, 0.0f}  // 맞음 반지름 0.5 — 두 대상의 맞는 구간이 겹친다
    };
    ProjectileSimulation simulation;
    ProjectileState      bullet = Util::makeBullet( 600.0f ); // 한 걸음(1/60 초)에 10 m
    bullet._pierceLeft          = 3;
    (void)simulation.spawn( bullet );

    vector<ProjectileEvent> listEvent;
    for ( int32 step = 0; step < 4; ++step )
    {
        Util::stepCollect( simulation, 1.0f / 60.0f, world, listEvent );
    }
    SW_REQUIRE_EQUAL( 2, Util::countOfType( listEvent, ProjectileEvent::Type::Hit ) );
    SW_EXPECT_EQUAL( 0u, listEvent[0]._hit._other._value );
    SW_EXPECT_EQUAL( 1u, listEvent[1]._hit._other._value );
    SW_REQUIRE_EQUAL( size_t( 1 ), simulation.getProjectiles().size() );
    SW_EXPECT_EQUAL( 1, simulation.getProjectiles()[0]._pierceLeft );
}

/** @brief [ProjectileTest] 튕김 수가 남으면 표면에서 반사되어 돌아오고, 다 쓰면 다음 표면에서 끝난다. 튕기지 않는 탄은 첫 표면에서 끝난다 */
SW_TEST_CASE( ProjectileTest, BounceReflectsOffSurfaces )
{
    LineWorld world;
    world._wallX = 1.0f;
    ProjectileSimulation bouncy;
    ProjectileState      ball = Util::makeBullet( 30.0f );
    ball._bounceLeft          = 1;
    ball._restitution         = 0.5f;
    (void)bouncy.spawn( ball );
    vector<ProjectileEvent> listEvent;
    for ( int32 step = 0; step < 5; ++step )
    {
        Util::stepCollect( bouncy, 1.0f / 60.0f, world, listEvent );
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), bouncy.getProjectiles().size() );
    SW_EXPECT_EQUAL( 1, Util::countOfType( listEvent, ProjectileEvent::Type::Bounced ) );
    SW_EXPECT_NEAR( -15.0f, bouncy.getProjectiles()[0]._velocity._x, kProjectileTolerance );
    SW_EXPECT_TRUE( bouncy.getProjectiles()[0]._position._x < 1.0f );

    ProjectileSimulation plain;
    (void)plain.spawn( Util::makeBullet( 30.0f ) );
    listEvent.clear();
    for ( int32 step = 0; step < 5; ++step )
    {
        Util::stepCollect( plain, 1.0f / 60.0f, world, listEvent );
    }
    SW_EXPECT_TRUE( plain.getProjectiles().empty() );
    SW_REQUIRE_EQUAL( 1, Util::countOfType( listEvent, ProjectileEvent::Type::Hit ) );
    SW_EXPECT_TRUE( listEvent[0]._hit._type == ProjectileHitType::Surface );
}

/**
 * @brief [ProjectileTest] 법선을 채우지 않은 표면 맞음은 튕기지 않고 오류를 남기며 그 자리에서 끝난다 — 법선의 기본값이 0 이라 위(+Y)로 튕기지 않는다.
 *        맞음 법선이 없으면 데칼 · 튕김이 면을 알 수 없다(사격장 히트스캔의 `ShooterPlayer.HitNormalMissing` 과 같은 규칙).
 */
SW_TEST_CASE( ProjectileTest, BounceWithoutANormalEndsTheProjectile )
{
    LineWorld world;
    world._wallX       = 1.0f;
    world._bWallNormal = false;
    ProjectileSimulation simulation;
    ProjectileState      ball = Util::makeBullet( 30.0f );
    ball._bounceLeft          = 1;
    ball._restitution         = 0.5f;
    (void)simulation.spawn( ball );
    vector<ProjectileEvent> listEvent;
    SW_EXPECT_LOG( "Projectile.BounceNormalMissing" );
    for ( int32 step = 0; step < 5; ++step )
    {
        Util::stepCollect( simulation, 1.0f / 60.0f, world, listEvent );
    }
    SW_EXPECT_TRUE( simulation.getProjectiles().empty() );
    SW_EXPECT_EQUAL( 0, Util::countOfType( listEvent, ProjectileEvent::Type::Bounced ) );
    SW_REQUIRE_EQUAL( 1, Util::countOfType( listEvent, ProjectileEvent::Type::Hit ) );
    SW_EXPECT_TRUE( listEvent[0]._hit._normal.getLengthSquared() == 0.0f );
}

/** @brief [ProjectileTest] 구 · 원 몸의 맞음 법선은 가운데에서 맞은 점 쪽이고, 가운데를 지나면 탄이 온 쪽이다. 갈 곳도 없으면 0 이다(채운 척하지 않는다) */
SW_TEST_CASE( ProjectileTest, BodyNormalPointsOutOfTheBody )
{
    const float3 side = ProjectileHit::makeBodyNormal( float3{ 2.0f, 0.5f, 0.0f }, float3{ 2.0f, 0.0f, 0.0f }, float3{ 1.0f, 0.0f, 0.0f } );
    SW_EXPECT_NEAR( 1.0f, side._y, kProjectileTolerance );
    const float3 through = ProjectileHit::makeBodyNormal( float3{ 2.0f, 0.0f, 0.0f }, float3{ 2.0f, 0.0f, 0.0f }, float3{ 3.0f, 0.0f, 0.0f } );
    SW_EXPECT_NEAR( -1.0f, through._x, kProjectileTolerance );
    const float3 none = ProjectileHit::makeBodyNormal( float3{}, float3{}, float3{} );
    SW_EXPECT_TRUE( none.getLengthSquared() == 0.0f );
}

/** @brief [ProjectileTest] 유도탄은 대상 쪽으로 꺾이고 속력은 그대로다. 평면 제약이 있으면 평면 밖으로 나가지 않는다 */
SW_TEST_CASE( ProjectileTest, HomingTurnsTowardTheTargetInThePlane )
{
    LineWorld world;
    world._listTarget = {
        float3{ 0.0f, 10.0f, 10.0f }
    };
    world._hitRadius = 0.0f;
    ProjectileSimulation simulation;
    simulation.setPlaneNormal( float3{ 0.0f, 0.0f, 1.0f } ); // 2D(XY) 키트와 같은 평면
    ProjectileState missile = Util::makeBullet( 10.0f );
    missile._target         = ProjectileTargetID{ 0 };
    missile._turnRate       = MathUtil::toRadian( 90.0f );
    (void)simulation.spawn( missile );
    vector<ProjectileEvent> listEvent;
    for ( int32 step = 0; step < 30; ++step )
    {
        Util::stepCollect( simulation, 1.0f / 60.0f, world, listEvent );
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), simulation.getProjectiles().size() );
    const ProjectileState& flying = simulation.getProjectiles()[0];
    SW_EXPECT_TRUE( flying._velocity._y > 0.0f );
    SW_EXPECT_NEAR( 0.0f, flying._velocity._z, kProjectileTolerance );
    SW_EXPECT_NEAR( 0.0f, flying._position._z, kProjectileTolerance );
    SW_EXPECT_NEAR( 10.0f, flying.getSpeed(), kProjectileTolerance );
}

/** @brief [ProjectileTest] 사거리 끝에서 정확히 끝나고(실수 합이 모자라 남지 않는다), 수명이 다하면 움직이지 않은 채 끝난다 */
SW_TEST_CASE( ProjectileTest, RangeAndLifetimeEndTheProjectile )
{
    LineWorld            world;
    ProjectileSimulation simulation;
    ProjectileState      ranged = Util::makeBullet( 7.0f );
    ranged._range               = 1.0f;
    (void)simulation.spawn( ranged );
    ProjectileState timed = Util::makeBullet( 0.0f );
    timed._lifetime       = Duration::fromMilliseconds( 50 );
    (void)simulation.spawn( timed );

    vector<ProjectileEvent> listEvent;
    for ( int32 step = 0; step < 20; ++step )
    {
        Util::stepCollect( simulation, 1.0f / 60.0f, world, listEvent );
    }
    SW_EXPECT_TRUE( simulation.getProjectiles().empty() );
    SW_REQUIRE_EQUAL( 2, Util::countOfType( listEvent, ProjectileEvent::Type::Expired ) );
    for ( const ProjectileEvent& event : listEvent )
    {
        if ( event._projectile._range > 0.0f )
            SW_EXPECT_NEAR( 1.0f, event._projectile._position._x, kProjectileTolerance );
    }
}

/** @brief [ProjectileTest] 상태를 쓰고 읽은 시뮬레이션은 같은 걸음을 같은 결과로 돈다. 깨진 값(다음 id 이상의 id)은 받지 않는다 */
SW_TEST_CASE( ProjectileTest, StateRoundTripIsDeterministic )
{
    LineWorld world;
    world._listTarget = {
        float3{ 3.0f, 1.0f, 0.0f }
    };
    ProjectileSimulation original;
    ProjectileState      missile = Util::makeBullet( 5.0f );
    missile._target              = ProjectileTargetID{ 0 };
    missile._turnRate            = 2.0f;
    missile._gravity             = 1.0f;
    missile._drag                = 0.1f;
    (void)original.spawn( missile );
    vector<ProjectileEvent> listEvent;
    Util::stepCollect( original, 1.0f / 60.0f, world, listEvent );

    Archive written;
    original.writeState( written );
    ProjectileSimulation restored;
    Archive              reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    for ( int32 step = 0; step < 10; ++step )
    {
        Util::stepCollect( original, 1.0f / 60.0f, world, listEvent );
        Util::stepCollect( restored, 1.0f / 60.0f, world, listEvent );
    }
    SW_REQUIRE_EQUAL( original.getProjectiles().size(), restored.getProjectiles().size() );
    SW_EXPECT_TRUE( original.getProjectiles()[0]._position == restored.getProjectiles()[0]._position );
    SW_EXPECT_EQUAL( ProjectileSimulationTestAccess::getNextID( original ), ProjectileSimulationTestAccess::getNextID( restored ) );

    Archive again;
    original.writeState( again );
    vector<uint8> listByte;
    again.writeData( listByte );
    const uint32 craftedNextID = 1; // 다음 id 가 1 이면 id 1 인 탄은 있을 수 없다
    Memory::copy( listByte.data(), &craftedNextID, sizeof( craftedNextID ) );
    ProjectileSimulation refused;
    Archive              readingFixture( listByte.data(), listByte.size() );
    SW_EXPECT_FALSE( refused.readState( readingFixture ) );
    SW_EXPECT_TRUE( refused.getProjectiles().empty() );
}

/** @brief [ProjectileTest] 박힌 물체의 id 는 쓸 때 기록되고 읽을 때 표의 새 id 가 된다 — 다른 실행에서 옛 id 를 따라가지 않는다 */
SW_TEST_CASE( ProjectileTest, StateRemapsStuckObjectID )
{
    ProjectileSimulation original;
    (void)original.spawn( Util::makeBullet( 5.0f ) );
    original.getMutableProjectiles()[0]._stuckObject = 41;

    vector<uint64> listRecorded;
    Archive        written;
    written.setObjectIDRecord( &listRecorded );
    original.writeState( written );
    SW_EXPECT_TRUE( listRecorded == vector<uint64>{ 41 } );

    ObjectIDRemap remap;
    remap._mapObjectID.insert_or_assign( uint64{ 41 }, uint64{ 97 } );
    Archive reading( written.getData(), written.getSize() );
    reading.setObjectIDRemap( &remap );
    ProjectileSimulation restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( uint64{ 97 }, restored.getProjectiles()[0]._stuckObject );
}

/** @brief [ProjectileTest] 같은 id 가 둘인 상태 바이트는 거절한다 — 받으면 id 로 탄을 찾는 쪽(복제 · 맞힘 처리)이 다른 탄을 집는다 */
SW_TEST_CASE( ProjectileTest, StateWithDuplicateIDIsRefused )
{
    ProjectileSimulation original;
    const uint32         firstID = original.spawn( Util::makeBullet( 5.0f ) );
    (void)original.spawn( Util::makeBullet( 6.0f ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, original.getProjectiles().size() );
    original.getMutableProjectiles()[1]._id = firstID; // 쓰기는 고친 값을 그대로 싣는다

    Archive written;
    original.writeState( written );
    ProjectileSimulation refused;
    Archive              reading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( refused.readState( reading ) );
    SW_EXPECT_TRUE( refused.getProjectiles().empty() );
}

/** @brief [ProjectileTest] step 은 이번 걸음의 사건만 돌려준다 — 지난 걸음의 사건이 남지 않고, 시간이 흐르지 않은 걸음은 비어 있다 */
SW_TEST_CASE( ProjectileTest, StepReturnsOnlyThisStepEvents )
{
    LineWorld world;
    world._listTarget = {
        float3{ 1.0f, 0.0f, 0.0f }
    };
    ProjectileSimulation simulation;
    (void)simulation.spawn( Util::makeBullet( 120.0f ) ); // id 는 쓰지 않는다

    int32 hitCount = 0;
    for ( int32 step = 0; step < 10; ++step )
    {
        hitCount += Util::countOfType( simulation.step( 1.0f / 60.0f, world ), ProjectileEvent::Type::Hit );
    }
    SW_EXPECT_EQUAL( 1, hitCount );
    SW_EXPECT_TRUE( simulation.step( 0.0f, world ).empty() );
}

/**
 * @brief [ProjectileTest] 꿰뚫은 대상은 상한 없이 모두 기억하고 상태 바이트로 오가며, 튕기거나 되받아치면 잊는다
 * @details 예전에는 고리 8 칸이라 아홉째를 꿰뚫으면 첫째를 잊어 다시 맞힐 수 있었다. 변이: 기억을 고정 칸 고리로 되돌리면 첫 단언이 진다.
 */
SW_TEST_CASE( ProjectileTest, PierceMemoryHasNoLimit )
{
    ProjectileState  bullet       = Util::makeBullet( 10.0f );
    constexpr uint32 kTargetCount = 20;
    for ( uint32 target = 0; target < kTargetCount; ++target )
    {
        bullet.rememberHit( ProjectileTargetID{ target } );
    }
    bullet.rememberHit( ProjectileTargetID{ 3 } ); // 겹쳐 넣지 않는다
    bullet.rememberHit( ProjectileTargetID{} );    // 없음은 넣지 않는다
    for ( uint32 target = 0; target < kTargetCount; ++target )
    {
        SW_EXPECT_TRUE( bullet.hasHit( ProjectileTargetID{ target } ) );
    }
    SW_EXPECT_FALSE( bullet.hasHit( ProjectileTargetID{ kTargetCount } ) );
    SW_EXPECT_FALSE( bullet.hasHit( ProjectileTargetID{} ) );
    SW_EXPECT_EQUAL( size_t( kTargetCount ), bullet._listHitTarget.size() );
    // 첨자를 쓰는 쪽(조종사 · 차)의 왕복이다. 음수는 없음이고, 저장 바이트는 예전 -1 과 같다.
    SW_EXPECT_EQUAL( -1, ProjectileTargetID::fromIndex( -1 ).toIndex() );
    SW_EXPECT_EQUAL( 4, ProjectileTargetID::fromIndex( 4 ).toIndex() );
    SW_EXPECT_EQUAL( 0xFFFFFFFFu, ProjectileTargetID::fromIndex( -1 )._value );

    ProjectileSimulation original;
    (void)original.spawn( bullet );
    Archive written;
    original.writeState( written );
    ProjectileSimulation restored;
    Archive              reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), restored.getProjectiles().size() );
    SW_EXPECT_TRUE( restored.getProjectiles()[0].hasHit( ProjectileTargetID{ 0 } ) );
    SW_EXPECT_TRUE( restored.getProjectiles()[0].hasHit( ProjectileTargetID{ kTargetCount - 1 } ) );

    bullet.deflect( 1, 1.0f, 1.0f );
    SW_EXPECT_FALSE( bullet.hasHit( ProjectileTargetID{ 0 } ) );
}

/** @brief [ProjectileTest] 확률 줄은 탄 id · 시각 씨앗으로 뽑는다 — 같은 입력이면 같은 탄이 박힌다 */
SW_TEST_CASE( ProjectileTest, ChanceRowIsDeterministic )
{
    ReactionWorld world;
    world.addRow( SurfaceProjectileResult::Stick )._chance = 0.5f;
    world.addRow( SurfaceProjectileResult::Destroy );

    const vector<uint32> listFirst  = collectStuckIDs( world, 64 );
    const vector<uint32> listSecond = collectStuckIDs( world, 64 );
    SW_EXPECT_TRUE( listFirst == listSecond );
    SW_EXPECT_TRUE( listFirst.size() > 8 && listFirst.size() < 56 );
}

/** @brief [ProjectileTest] 박힌 탄은 물체를 따라가고 상태로 오가며, 개수 상한 · 회수 · 물체 사라짐으로 없어진다 */
SW_TEST_CASE( ProjectileTest, StuckShotFollowsAndIsCappedAndRecovered )
{
    ReactionWorld world;
    world.addRow( SurfaceProjectileResult::Stick )._maxStuck = 2;

    ProjectileSimulation simulation;
    (void)simulation.spawn( Util::makeBullet( 60.0f ) );
    (void)simulation.step( 1.0f / 30.0f, world );
    SW_REQUIRE_EQUAL( size_t( 1 ), simulation.getProjectiles().size() );
    SW_REQUIRE_TRUE( simulation.getProjectiles()[0]._bStuck == SW_TRUE );

    Archive written;
    simulation.writeState( written );
    ProjectileSimulation restored;
    Archive              reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    world._anchorPosition = float3{ 1.0f, 2.0f, 0.0f };
    (void)restored.step( 1.0f / 60.0f, world );
    SW_REQUIRE_EQUAL( size_t( 1 ), restored.getProjectiles().size() );
    SW_EXPECT_NEAR( 2.0f, restored.getProjectiles()[0]._position._y, kProjectileTolerance );

    // 상한 2: 세 번째가 박히면 가장 오래된 것이 끝난다.
    (void)restored.spawn( Util::makeBullet( 60.0f ) );
    (void)restored.step( 1.0f / 30.0f, world );
    (void)restored.spawn( Util::makeBullet( 60.0f ) );
    (void)restored.step( 1.0f / 30.0f, world );
    SW_EXPECT_EQUAL( size_t( 2 ), restored.getProjectiles().size() );

    vector<ProjectileState> listTaken;
    SW_EXPECT_EQUAL( 2u, restored.takeStuck( float3{ 1.0f, 2.0f, 0.0f }, 5.0f, listTaken ) );
    SW_EXPECT_TRUE( restored.getProjectiles().empty() );

    world._bAnchor = false;
    (void)simulation.step( 1.0f / 60.0f, world );
    SW_EXPECT_TRUE( simulation.getProjectiles().empty() );
}

/** @brief [ProjectileTest] 관통 줄은 속도 · 피해를 줄이고 지나가며, 관통 깊이보다 두꺼운 벽에서는 멈춘다 */
SW_TEST_CASE( ProjectileTest, PenetrateRowPassesThinWallsOnly )
{
    ReactionWorld       world;
    SurfaceReactionDef& row = world.addRow( SurfaceProjectileResult::Pierce );
    row._penetrationDepth   = 0.3f;
    row._speedScale         = 0.5f;
    world._thickness        = 0.2f;

    ProjectileSimulation thin;
    (void)thin.spawn( Util::makeBullet( 60.0f ) );
    for ( int32 step = 0; step < 3; ++step )
    {
        (void)thin.step( 1.0f / 30.0f, world );
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), thin.getProjectiles().size() );
    SW_EXPECT_NEAR( 30.0f, thin.getProjectiles()[0]._velocity._x, kProjectileTolerance );
    SW_EXPECT_NEAR( 0.5f, thin.getProjectiles()[0]._damage, kProjectileTolerance );

    world._thickness = 2.0f;
    ProjectileSimulation wide;
    (void)wide.spawn( Util::makeBullet( 60.0f ) );
    for ( int32 step = 0; step < 3; ++step )
    {
        (void)wide.step( 1.0f / 30.0f, world );
    }
    SW_EXPECT_TRUE( wide.getProjectiles().empty() );
}

/** @brief [ProjectileTest] 물수제비 줄은 빠르고 비스듬할 때만 튄다. 반응 줄이 없는 탄은 수면을 그냥 지나고 물속에서 밀도대로 뜨거나 가라앉는다 */
SW_TEST_CASE( ProjectileTest, WaterSurfaceSkipsOrPassesAndBuoys )
{
    ReactionWorld world;
    world._bWater          = true;
    SurfaceReactionDef& row = world.addRow( SurfaceProjectileResult::Bounce );
    row._minSpeed           = 20.0f;

    ProjectileSimulation fast;
    (void)fast.spawn( Util::makeBullet( 60.0f ) );
    (void)fast.step( 1.0f / 30.0f, world );
    SW_REQUIRE_EQUAL( size_t( 1 ), fast.getProjectiles().size() );
    SW_EXPECT_TRUE( fast.getProjectiles()[0]._velocity._x < 0.0f );

    ProjectileSimulation slow;
    (void)slow.spawn( Util::makeBullet( 10.0f ) ); // 속도 조건에 못 미쳐 줄이 없다
    for ( int32 step = 0; step < 10; ++step )
    {
        (void)slow.step( 1.0f / 30.0f, world );
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), slow.getProjectiles().size() );
    SW_EXPECT_TRUE( slow.getProjectiles()[0]._position._x > world._wallX );

    ReactionWorld        water;
    ProjectileSimulation floating;
    water._wallX = 1000.0f;
    for ( const float32 density : { 0.5f, 4.0f } )
    {
        ProjectileState body = Util::makeBullet( 0.0f );
        body._position       = float3{ 0.0f, -5.0f, 0.0f };
        body._gravity        = 10.0f;
        body._density        = density;
        (void)floating.spawn( body );
    }
    (void)floating.step( 0.1f, water );
    SW_REQUIRE_EQUAL( size_t( 2 ), floating.getProjectiles().size() );
    SW_EXPECT_TRUE( floating.getProjectiles()[0]._velocity._y > 0.0f );
    SW_EXPECT_TRUE( floating.getProjectiles()[1]._velocity._y < 0.0f );
}

SW_TEST_FILE_END()
