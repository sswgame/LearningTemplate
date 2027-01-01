#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechArenaSimulation.h"
#include "Game/Framework/Kits/Genre/Action/MechArena/MechArenaSnapshot.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMechArenaSimulation )

// 기체 대전 키트의 규칙: 사격 · 탄창 · 유도탄 · 근접 콤보 · 다운과 기상 · 부스트 과열 · 점프와 부유 · 변형 · 스킬 · 팀 게이지와 리스폰 · 기체 교체 · 승패 · 스냅샷 · 상태 왕복 · 카탈로그.
// 결함: 격추 중 기체를 바꾸면 스냅샷이 새 기체의 슬롯 번호로 옛 기체의 무기 목록 밖을 읽었다 · 셋 이상의 판에서 게이지가 바닥난 팀의 조종사가 내려가지 않았다 · 모르는 스킬을 말없이 뺐다 ·
// 없는 무기 · 기술을 가리키는 슬롯이 아무 일도 하지 않았다 · 판이 끝나면 근접 슬롯이 남았다 · 겹친 기체 · 스킬 id 가 앞 정의를 덮어썼다 · 상태 읽기가 범위 밖 근접 슬롯 · 참가자 · 록온 대상과 음수 전적 · 탄 수치를 받았다. 키트 Game_MechArena(nogpu).

using namespace sw;

namespace
{
    /** @struct MechArenaSimulationTestAccess @brief `MechArenaSimulation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MechArenaSimulationTestAccess
    {
        static constexpr const utf8* kComputeModifier = "computeModifier";

        static float32 computeModifier( const MechArenaSimulation& self, int32 pilot, const hashed_string& name ) { return test::ReflectedMethod<float32( int32, const hashed_string& )>::call( self, kComputeModifier, pilot, name ); }
    };

    /** @brief 지금까지 돈 걸음 수입니다(`_tick` 은 `PROPERTY( RuntimeState )` 칸). */
    uint32 getTick( const MechArenaSimulation& world ) { return test::ReflectedFieldRead::read<uint32>( world, "_tick" ); }

    constexpr const utf8* kMechWeaponXML = R"xml(<WeaponCatalog>
  <Weapon id="rifle" projectile="beam" accepts="tag(Ammo.MechBeam)" fireInterval="0.1" reloadTime="0.2" minSpread="0" maxSpread="0" spreadPerShot="0" magazineSize="3" maxReserveAmmo="3"/>
</WeaponCatalog>)xml";

    // 주무기의 탄(무기와 탄은 따로 적고 무기가 받음 조건으로 고른다)과 특수기의 탄(슬롯이 `projectile` 로 가리킨다). 광선 · 미사일은 중력을 받지 않는다. `flat` 은 사거리가 없어 특수기가 받지 않는다.
    constexpr const utf8* kMechProjectileXML = R"(<ProjectileCatalog>
  <Projectile id="beam" tags="Ammo.MechBeam" damage="10" range="100" speed="0" gravityScale="0"/>
  <Projectile id="missile" tags="Ammo.MechMissile" damage="20" range="100" speed="10" gravityScale="0"/>
  <Projectile id="flat" tags="Ammo.MechMissile" damage="20" range="0" speed="10" gravityScale="0"/>
</ProjectileCatalog>)";

    constexpr const utf8* kMechMoveXML = R"(<MoveCatalog>
  <Move id="slash1" startup="2" active="2" recovery="6" damage="15" hitstun="4"><Cancel moves="slash2" from="1" to="9"/></Move>
  <Move id="slash2" startup="2" active="2" recovery="2" damage="20" hitstun="4" knockdown="true"/>
  <Combo id="saber" moves="slash1,slash2"/>
</MoveCatalog>)";

    constexpr const utf8* kMechCatalogXML = R"(<MechCatalog deckCostLimit="2000">
  <Class id="Near"><Modifier melee="2" shot="0.5"/></Class>
  <Class id="Far"><Modifier down="2"/></Class>
  <Mech id="gunner" name="Gunner" cost="300" hp="100" down="100" downRecovery="0" downTime="1" wakeInvulnerable="1" boostRegen="0" overheatPenalty="0" dashSpeed="20" dashTime="0.1" dashCost="25" jumpCost="15" jumpSpeed="10" hoverPerSecond="30" lockOnBreak="1.2">
    <Weapon id="rifle" type="Shot" weapon="rifle" down="10" stagger="0.2" knockback="1"/>
    <Weapon id="missile" type="Special" projectile="missile" homing="90" cooldown="1" down="0" stagger="0"/>
    <Weapon id="saber" type="Melee" combo="saber" range="2" down="0"/>
  </Mech>
  <Mech id="brawler" name="Brawler" class="Near" cost="300" hp="100" down="100" downTime="1" boostRegen="0" lockOnBreak="1.2">
    <Weapon id="saber" type="Melee" combo="saber" range="2" down="0"/>
  </Mech>
  <Mech id="sniper" name="Sniper" class="Far" cost="300" hp="100" down="100" downRecovery="0" boostRegen="0" lockOnBreak="1.2"/>
  <Mech id="plain" name="Plain" cost="200" hp="100" boostRegen="0" lockOnBreak="1.2"/>
  <Mech id="heavy" name="Heavy" cost="900" hp="300" boostRegen="0" lockOnBreak="1.2">
    <Weapon id="rifle" type="Shot" weapon="rifle"/>
  </Mech>
  <Mech id="flyer" name="Flyer" cost="300" hp="100" transformTime="1" skillSlots="1" boostRegen="0" lockOnBreak="1.2">
    <Mode id="ms" speed="9"><Weapon id="rifle" type="Shot" weapon="rifle"/></Mode>
    <Mode id="jet" speed="20"><Weapon id="missile" type="Special" projectile="missile" down="0"/></Mode>
  </Mech>
  <Mech id="ghostspecial" name="GhostSpecial" cost="100" lockOnBreak="1.2"><Weapon id="x" type="Special" projectile="ghost"/></Mech>
  <Mech id="flatspecial" name="FlatSpecial" cost="100" lockOnBreak="1.2"><Weapon id="x" type="Special" projectile="flat"/></Mech>
  <Mech id="ghostgun" name="GhostGun" cost="100" lockOnBreak="1.2"><Weapon id="x" type="Shot" weapon="ghost"/></Mech>
  <Mech id="ghostmove" name="GhostMove" cost="100" lockOnBreak="1.2"><Weapon id="x" type="Melee" combo="ghost" range="1"/></Mech>
  <Mech id="nomoves" name="NoMoves" cost="100" lockOnBreak="1.2"><Weapon id="x" type="Melee" range="1"/></Mech>
  <Skill id="iron" trigger="Manual" duration="1" cooldown="5"><Stats defense="2"/></Skill>
  <Skill id="rage" trigger="HealthBelow" threshold="0.5" duration="100"><Stats attack="2"/></Skill>
  <Skill id="revenge" trigger="OnDown" duration="100"><Stats speed="2"/></Skill>
  <Skill id="reborn" trigger="OnRespawn" duration="100"><Stats boostRegen="3"/></Skill>
</MechCatalog>)";

    constexpr float32 kMechStep      = 0.05f;
    constexpr float32 kMechTolerance = MathUtil::kCoarseEpsilon;

    // 조종사 상태의 머리 배치(조종사 머리부터의 바이트). 꾸민 바이트를 쓰려고 적는다.
    constexpr size_t kMechFieldTeam        = 0;
    constexpr size_t kMechFieldDeck        = 4;
    constexpr size_t kMechFieldNextDeck    = 8;
    constexpr size_t kMechFieldMode        = 12;
    constexpr size_t kMechFieldCombo       = 16;
    constexpr size_t kMechFieldMeleeSlot   = 20;
    constexpr size_t kMechFieldKills       = 24;
    constexpr size_t kMechFieldDeaths      = 28;
    constexpr size_t kMechFieldState       = 32;
    constexpr size_t kMechFieldGrounded    = 33;
    constexpr size_t kMechFieldParticipant = 37; ///< 개수(uint32) 뒤에 번호들
    constexpr size_t kMechPositionsSize    = 48; ///< 위치, 속도, 앞, 대시 방향
    constexpr size_t kMechTimersSize       = 12; ///< 대시, 경직, 변형 쿨다운
    constexpr size_t kMechInputSize        = 13; ///< 이동 둘, 스킬 슬롯, 버튼 비트 한 바이트
    // 탄 한 줄(정의 이름 "missile" 7 글자). 칸 자리는 줄 끝에서 잰 `kStateOffset*` 를 줄 앞에서 잰 자리로 바꿔 쓴다.
    using ProjectileAt                          = ProjectileSimulation;
    constexpr size_t kMechProjectileSize        = ProjectileAt::kStateOffsetNameLength + 7;
    constexpr size_t kMechProjectileVelocity    = kMechProjectileSize - ProjectileAt::kStateOffsetVelocity;
    constexpr size_t kMechProjectileRange       = kMechProjectileSize - ProjectileAt::kStateOffsetRange;
    constexpr size_t kMechProjectileRestitution = kMechProjectileSize - ProjectileAt::kStateOffsetRestitution;
    constexpr size_t kMechProjectilePayload     = kMechProjectileSize - ProjectileAt::kStateOffsetPayload;
    constexpr size_t kMechProjectileOwner       = kMechProjectileSize - ProjectileAt::kStateOffsetOwner;

    /** @brief 카탈로그와 판 하나입니다. 팀은 A(0), B(1)로 시작합니다. */
    struct MechArenaRulesTest
    {
        WeaponCatalog          _weapons{};
        ProjectileCatalog      _projectiles{};
        MoveCatalog            _moves{};
        MechCatalog            _mechs{};
        MechArenaRules         _settings{};
        optional<MechArenaSimulation> _world{};
        vector<MechArenaEvent> _listEvent{};

        MechArenaRulesTest()
        {
            SW_REQUIRE_TRUE( _weapons.loadFromDetachedText( kMechWeaponXML, "MechArenaTest" ) );
            SW_REQUIRE_TRUE( _projectiles.loadFromDetachedText( kMechProjectileXML, "MechArenaTest" ) );
            SW_REQUIRE_TRUE( _moves.loadFromDetachedText( kMechMoveXML, "MechArenaTest" ) );
            SW_REQUIRE_TRUE( _mechs.loadFromDetachedText( kMechCatalogXML, "MechArenaTest" ) );
            _settings._fixedStep           = kMechStep;
            _settings._respawnDelay        = Duration::fromSeconds( 0.5 );
            _settings._respawnInvulnerable = Duration::zero();
        }

        /** @brief 이 픽스처의 카탈로그로 빈 판을 만듭니다. 설정이 거절되면 비어 있습니다. */
        [[nodiscard]] optional<MechArenaSimulation> makeWorld( const MechArenaRules& rules ) const { return MechArenaSimulation::make( rules, _mechs, _weapons, _projectiles, _moves ); }

        [[nodiscard]] bool open()
        {
            optional<MechArenaSimulation> made = makeWorld( _settings );
            if ( made.has_value() == false )
                return false;
            _world.emplace( std::move( *made ) );
            (void)_world->addTeam( hashed_string( "A" ) );
            (void)_world->addTeam( hashed_string( "B" ) );
            return true;
        }

        expected<int32> addPilot( int32 team, const float3& position, const vector<hashed_string>& listMech, const vector<hashed_string>& listSkill = {} )
        {
            MechPilotDesc config;
            config._listMechID    = listMech;
            config._listSkillID   = listSkill;
            config._spawnPosition = position;
            config._team          = team;
            return _world->addPilot( config );
        }

        /** @brief 0 번(A, 원점)과 1 번(B, +Z 로 @p distance)을 세우고 시작합니다. */
        [[nodiscard]] bool openDuel( const utf8* pMech0, const utf8* pMech1, float32 distance = 10.0f )
        {
            if ( open() == false )
                return false;
            if ( addPilot( 0, float3{}, { hashed_string( pMech0 ) } ) != 0 || addPilot( 1, float3{ 0.0f, 0.0f, distance }, { hashed_string( pMech1 ) } ) != 1 )
                return false;
            _world->start();
            return true;
        }

        /** @brief 걸음 수를 세어 진행합니다(시간을 넘기면 float 누적이 걸음 수를 흔든다). */
        void step( int32 stepCount )
        {
            const uint32 target = getTick( *_world ) + static_cast<uint32>( stepCount );
            for ( int32 guard = 0; guard < stepCount * 2 && getTick( *_world ) < target; ++guard )
            {
                _world->update( GameSeconds{ kMechStep } );
            }
        }

        const MechArenaSimulation::Pilot& pilot( int32 index ) const { return *_world->findPilot( index ); }

        void kill( int32 attacker, int32 victim ) { _world->applyDamage( attacker, victim, 1.0e6f, 0.0f, sw::Duration::zero() ); }

        int32 countEvents( MechArenaEvent::Type type )
        {
            vector<MechArenaEvent> listNew;
            _world->pollEvents( listNew );
            for ( const MechArenaEvent& event : listNew )
            {
                _listEvent.push_back( event );
            }
            int32 count = 0;
            for ( const MechArenaEvent& event : _listEvent )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }

        /** @brief 그 종류의 마지막 알림입니다(없으면 nullptr). */
        const MechArenaEvent* findLastEvent( MechArenaEvent::Type type )
        {
            (void)countEvents( type );
            for ( auto it = _listEvent.rbegin(); it != _listEvent.rend(); ++it )
            {
                if ( it->_type == type )
                    return &*it;
            }
            return nullptr;
        }

        /** @brief 0 번 조종사 머리가 상태 바이트에서 시작하는 자리입니다. 앞의 구간을 같은 함수로 다시 써서 잽니다(리플렉션 본문은 머리 + 칸 길이). */
        size_t computePilotHead() const
        {
            Archive prefix;
            prefix << _settings._seed; // 판의 씨앗(고정 걸음 누적기는 리플렉션 본문에 든다)
            _world->getMatch().writeState( prefix );
            prefix << static_cast<uint32>( _world->getPilotCount() );
            const MechArenaSimulation::Pilot& first = pilot( 0 );
            prefix << static_cast<uint32>( first._listDeckMech.size() );
            for ( const MechDef* pMech : first._listDeckMech )
            {
                StateIO::writeName( prefix, pMech->_id );
            }
            prefix << static_cast<uint32>( first._listSkill.size() );
            for ( const MechSkillDef* pSkill : first._listSkill )
            {
                StateIO::writeName( prefix, pSkill->_id );
            }
            prefix << first._spawnPosition;
            return StateBytesTestUtil::computeReflectedBytes( *_world ) + static_cast<size_t>( prefix.getSize() );
        }

        /** @brief 0 번 조종사의 록온 대상이 상태 바이트에서 시작하는 자리입니다. 스킬 없는 조종사만 됩니다. */
        size_t computeLockOnOffset() const
        {
            const MechArenaSimulation::Pilot& first = pilot( 0 );
            Archive          healthMachine;
            first._healthStateMachine.writeState( healthMachine );
            Archive boost;
            first._boost.writeState( boost );
            // 록온(`LockOnSelector`)은 리플렉션 형식이라 대상 칸이 그 머리 뒤에 온다
            return StateIO::kReflectedHeaderBytes + computePilotHead() + kMechFieldParticipant + 4 + 4 * first._listParticipant.size() + kMechPositionsSize + kMechTimersSize + 2 * kMechInputSize +
                   static_cast<size_t>( healthMachine.getSize() ) + static_cast<size_t>( boost.getSize() );
        }

        /** @brief 같은 카탈로그의 새 판에 바이트를 읽습니다. */
        bool readInFreshWorld( const vector<uint8>& listByte ) const
        {
            optional<MechArenaSimulation> target = makeWorld( _settings );
            if ( target.has_value() == false )
                return false;
            Archive reading( listByte.data(), listByte.size() );
            return target->readState( reading );
        }

        template <typename T>
        bool readPatched( size_t offset, T value )
        {
            vector<uint8> listByte = StateBytesTestUtil::computeStateBytes( *_world );
            Memory::copy( listByte.data() + offset, &value, sizeof( T ) );
            return readInFreshWorld( listByte );
        }
    };
} // namespace

/**
 * @brief [MechArenaRulesTest] 쏘면 앞의 적을 자동으로 잡아 광선이 맞고, 피해 · 다운치 · 경직 · 넉백이 들어간다
 */
SW_TEST_CASE_F( MechArenaRulesTest, ShotLocksOnAndHits )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    MechInput fire;
    fire.setDown( MechButton::Fire, true );
    _world->setInput( 0, fire );
    step( 1 );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Fired ) );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Hit ) );
    SW_EXPECT_NEAR( 90.0f, pilot( 1 )._healthStateMachine.getHealth(), kMechTolerance );
    SW_EXPECT_NEAR( 90.0f, pilot( 1 )._healthStateMachine.getPoise(), kMechTolerance );
    SW_EXPECT_NEAR( 11.0f, pilot( 1 )._position._z, kMechTolerance );
    SW_EXPECT_FALSE( pilot( 1 ).canAct() );
    SW_EXPECT_EQUAL( uint64( 2 ), pilot( 0 )._lockOn.getTarget() ); // 조종사 번호 + 1
    SW_EXPECT_EQUAL( 2, pilot( 0 )._listWeaponState[0].getMagazineAmmo() );
}

/**
 * @brief [MechArenaRulesTest] 연사는 간격마다 한 발이고, 탄창이 비면 예비탄으로 재장전한다
 */
SW_TEST_CASE_F( MechArenaRulesTest, MagazineEmptiesThenReloads )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "heavy" ) );
    MechInput fire;
    fire.setDown( MechButton::Fire, true );
    _world->setInput( 0, fire );
    step( 6 ); // 0.1 초 간격이면 1, 3, 5 걸음째에 쏜다
    SW_EXPECT_EQUAL( 3, countEvents( MechArenaEvent::Type::Fired ) );
    SW_EXPECT_EQUAL( 0, pilot( 0 )._listWeaponState[0].getMagazineAmmo() );
    step( 1 ); // 빈 탄창으로 당겼다
    SW_EXPECT_TRUE( pilot( 0 )._listWeaponState[0].isReloading() );
    _world->setInput( 0, MechInput{} );
    step( 6 );
    SW_EXPECT_FALSE( pilot( 0 )._listWeaponState[0].isReloading() );
    SW_EXPECT_EQUAL( 3, pilot( 0 )._listWeaponState[0].getMagazineAmmo() );
    SW_EXPECT_EQUAL( 0, pilot( 0 )._listWeaponState[0].getReserveAmmo() );
}

/**
 * @brief [MechArenaRulesTest] 같은 팀은 고르지도 맞히지도 않는다
 */
SW_TEST_CASE_F( MechArenaRulesTest, TeammatesAreNeitherLockedNorHit )
{
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( addPilot( 0, float3{}, { hashed_string( "gunner" ) } ) == 0 );
    SW_REQUIRE_TRUE( addPilot( 0, float3{ 0.0f, 0.0f, 10.0f }, { hashed_string( "gunner" ) } ) == 1 );
    _world->start();
    MechInput fire;
    fire.setDown( MechButton::Fire, true );
    _world->setInput( 0, fire );
    step( 1 );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Fired ) );
    SW_EXPECT_EQUAL( 0, countEvents( MechArenaEvent::Type::Hit ) );
    SW_EXPECT_FALSE( pilot( 0 )._lockOn.hasTarget() );
}

/**
 * @brief [MechArenaRulesTest] 록온 버튼은 다음 적으로 넘기고, 오른쪽 끝에서는 왼쪽 끝으로 돌아온다
 */
SW_TEST_CASE_F( MechArenaRulesTest, LockButtonWrapsAroundTheEnemies )
{
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( addPilot( 0, float3{}, { hashed_string( "gunner" ) } ) == 0 );
    SW_REQUIRE_TRUE( addPilot( 1, float3{ -3.0f, 0.0f, 10.0f }, { hashed_string( "gunner" ) } ) == 1 );
    SW_REQUIRE_TRUE( addPilot( 1, float3{ 4.0f, 0.0f, 10.0f }, { hashed_string( "gunner" ) } ) == 2 );
    _world->start();
    SW_EXPECT_FALSE( _world->findLockedPilot(0 ).has_value() );
    MechInput lock;
    lock.setDown( MechButton::LockOn, true );
    for ( const int32 expected : { 1, 2, 1, 2 } )
    {
        _world->setInput( 0, lock );
        step( 1 );
        SW_EXPECT_EQUAL( expected, _world->findLockedPilot(0 ).value_or( -1 ) );
        _world->setInput( 0, MechInput{} );
        step( 1 );
    }
}

/**
 * @brief [MechArenaRulesTest] 특수기는 탄을 날리고 쿨다운이 돌며, 유도탄은 옮겨 간 대상을 따라가 맞힌다
 */
SW_TEST_CASE_F( MechArenaRulesTest, HomingSpecialFollowsItsTarget )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    MechInput special;
    special.setDown( MechButton::Special, true );
    _world->setInput( 0, special );
    step( 1 );
    SW_REQUIRE_EQUAL( size_t( 1 ), _world->getProjectiles().size() );
    SW_EXPECT_EQUAL( 1, _world->getProjectiles()[0]._target.toIndex() );
    const MechArenaEvent* pFired = findLastEvent( MechArenaEvent::Type::Fired );
    SW_REQUIRE_TRUE( pFired != nullptr );
    SW_EXPECT_EQUAL( 1, pFired->_other.value() ); // 알림의 대상은 탄의 대상과 같다
    SW_EXPECT_TRUE( pilot( 0 )._listSpecialCooldown[1].isActive() );

    _world->setInput( 0, MechInput{} );
    step( 1 );
    _world->setInput( 0, special ); // 쿨다운 중이라 나가지 않는다
    step( 1 );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Fired ) );
    _world->setInput( 0, MechInput{} );

    _world->teleport( 1, float3{ 5.0f, 0.0f, 10.0f } );
    step( 40 );
    SW_EXPECT_NEAR( 80.0f, pilot( 1 )._healthStateMachine.getHealth(), kMechTolerance );
    SW_EXPECT_TRUE( _world->getProjectiles().empty() );
}

/**
 * @brief [MechArenaRulesTest] 사거리가 끝나거나 판 밖으로 나간 탄은 사라진다
 */
SW_TEST_CASE_F( MechArenaRulesTest, ProjectileExpiresAtRange )
{
    _settings._arenaHalfSize = 2.0f;
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( addPilot( 0, float3{}, { hashed_string( "gunner" ) } ) == 0 );
    SW_REQUIRE_TRUE( addPilot( 1, float3{ 2.0f, 0.0f, -2.0f }, { hashed_string( "gunner" ) } ) == 1 ); // 뒤에 있어 잡지 않으니 앞으로 곧게 간다
    _world->start();
    MechInput special;
    special.setDown( MechButton::Special, true );
    _world->setInput( 0, special );
    step( 1 );
    SW_REQUIRE_EQUAL( size_t( 1 ), _world->getProjectiles().size() );
    SW_EXPECT_EQUAL( -1, _world->getProjectiles()[0]._target.toIndex() );
    const MechArenaEvent* pFired = findLastEvent( MechArenaEvent::Type::Fired );
    SW_REQUIRE_TRUE( pFired != nullptr );
    SW_EXPECT_FALSE( pFired->_other.has_value() ); // 결함: 대상 없음 -1 이 값으로 실렸다
    step( 10 );
    SW_EXPECT_TRUE( _world->getProjectiles().empty() );
    SW_EXPECT_EQUAL( 0, countEvents( MechArenaEvent::Type::Hit ) );
}

/**
 * @brief [MechArenaRulesTest] 근접은 발생 프레임에 맞고 눌러 둔 다음 단이 캔슬 창에서 나가며, 눕히는 기술은 다운치를 채운다. 콤보 중에는 움직이지 않고 끝나면 풀린다
 */
SW_TEST_CASE_F( MechArenaRulesTest, MeleeComboAdvancesAndKnocksDown )
{
    SW_REQUIRE_TRUE( openDuel( "brawler", "gunner", 3.0f ) );
    MechInput melee;
    melee.setDown( MechButton::Melee, true );
    melee._moveX  = 1.0f;
    MechInput hold;
    hold._moveX = 1.0f;
    _world->setInput( 0, melee );
    step( 1 );
    SW_EXPECT_EQUAL( 0, pilot( 0 )._comboStage );
    SW_EXPECT_NEAR( 100.0f, pilot( 1 )._healthStateMachine.getHealth(), kMechTolerance );

    _world->setInput( 0, hold );
    step( 1 );
    SW_EXPECT_NEAR( 70.0f, pilot( 1 )._healthStateMachine.getHealth(), kMechTolerance ); // 15 x 근거리 근접 2
    SW_EXPECT_TRUE( pilot( 1 )._staggerRemaining.isActive() );

    _world->setInput( 0, melee );
    step( 1 );
    SW_EXPECT_EQUAL( 1, pilot( 0 )._comboStage );
    SW_EXPECT_EQUAL( 2, countEvents( MechArenaEvent::Type::ComboAdvanced ) );

    _world->setInput( 0, hold );
    step( 1 );
    SW_EXPECT_NEAR( 30.0f, pilot( 1 )._healthStateMachine.getHealth(), kMechTolerance ); // 20 x 2
    SW_EXPECT_TRUE( pilot( 1 )._state == MechPilotState::Down );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Downed ) );
    SW_EXPECT_NEAR( 0.0f, pilot( 0 )._position._x, kMechTolerance );

    step( 4 );
    SW_EXPECT_EQUAL( -1, pilot( 0 )._comboStage );
    SW_EXPECT_EQUAL( -1, pilot( 0 )._meleeSlot );
    step( 1 );
    SW_EXPECT_TRUE( pilot( 0 )._position._x > 0.0f ); // 다시 움직인다
}

/**
 * @brief [MechArenaRulesTest] 다운치가 차면 누워 있다가 기상 무적을 받고 일어난다. 누운 동안 조작이 없고, 분류 보정이 받는 다운치를 바꾼다
 */
SW_TEST_CASE_F( MechArenaRulesTest, DownThenWakeWithInvulnerability )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    _world->applyDamage( 0, 1, 1.0f, 100.0f, sw::Duration::zero() );
    SW_EXPECT_TRUE( pilot( 1 )._state == MechPilotState::Down );
    SW_EXPECT_FALSE( pilot( 1 ).canAct() );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Downed ) );
    _world->applyDamage( 0, 1, 1.0f, 100.0f, sw::Duration::zero() ); // 누운 채 맞아도 다시 쓰러지지 않는다
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Downed ) );
    SW_EXPECT_NEAR( 98.0f, pilot( 1 )._healthStateMachine.getHealth(), kMechTolerance );

    step( 21 );
    SW_EXPECT_TRUE( pilot( 1 )._state == MechPilotState::Active );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::WokeUp ) );
    SW_EXPECT_TRUE( pilot( 1 )._healthStateMachine.isInvulnerable() );
    SW_EXPECT_NEAR( 100.0f, pilot( 1 )._healthStateMachine.getPoise(), kMechTolerance );
    _world->applyDamage( 0, 1, 10.0f, 0.0f, sw::Duration::zero() );
    SW_EXPECT_NEAR( 98.0f, pilot( 1 )._healthStateMachine.getHealth(), kMechTolerance );
    SW_EXPECT_EQUAL( 2, countEvents( MechArenaEvent::Type::Hit ) );

    SW_REQUIRE_TRUE( openDuel( "gunner", "sniper" ) );
    _world->applyDamage( 0, 1, 0.0f, 30.0f, sw::Duration::zero() );
    SW_EXPECT_NEAR( 40.0f, pilot( 1 )._healthStateMachine.getPoise(), kMechTolerance ); // 원거리 보정 x2
}

/**
 * @brief [MechArenaRulesTest] 대시는 열을 올리고, 열이 다 차면 과열로 잠겨 대시와 점프가 나가지 않는다
 */
SW_TEST_CASE_F( MechArenaRulesTest, DashesOverheatTheBoost )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner", 100.0f ) );
    MechInput dash;
    dash.setDown( MechButton::Dash, true );
    for ( int32 press = 0; press < 4; ++press )
    {
        _world->setInput( 0, dash );
        step( 1 );
        _world->setInput( 0, MechInput{} );
        step( 1 );
    }
    SW_EXPECT_NEAR( 100.0f, pilot( 0 )._boost.getValue(), kMechTolerance );
    SW_EXPECT_TRUE( pilot( 0 )._boost.isOverheated() );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Overheated ) );

    step( 3 ); // 남은 대시가 끝난다
    const float32 before = pilot( 0 )._position._z;
    _world->setInput( 0, dash );
    step( 1 );
    SW_EXPECT_NEAR( before, pilot( 0 )._position._z, kMechTolerance );
    SW_EXPECT_FALSE( pilot( 0 )._dashRemaining.isActive() );
    MechInput jump;
    jump.setDown( MechButton::Jump, true );
    _world->setInput( 0, jump );
    step( 1 );
    SW_EXPECT_EQUAL( SW_TRUE, pilot( 0 )._bGrounded );
}

/**
 * @brief [MechArenaRulesTest] 점프는 땅에서만 나가고 내려오면 땅에 닿으며, 공중에서 누르고 있으면 부유한다
 */
SW_TEST_CASE_F( MechArenaRulesTest, JumpAndHover )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner", 100.0f ) );
    MechInput jump;
    jump.setDown( MechButton::Jump, true );
    _world->setInput( 0, jump );
    step( 1 );
    SW_EXPECT_EQUAL( SW_FALSE, pilot( 0 )._bGrounded );
    SW_EXPECT_NEAR( 15.0f, pilot( 0 )._boost.getValue(), kMechTolerance );
    _world->setInput( 0, MechInput{} );
    step( 1 );
    _world->setInput( 0, jump ); // 공중의 두 번째 점프
    step( 1 );
    SW_EXPECT_NEAR( 15.0f, pilot( 0 )._boost.getValue(), kMechTolerance );

    _world->setInput( 0, MechInput{} );
    step( 5 ); // 초속 10, 중력 25 면 8 걸음째에 정점이다
    MechInput hover;
    hover.setDown( MechButton::Hover, true );
    _world->setInput( 0, hover );
    step( 1 );
    const float32 height = pilot( 0 )._position._y;
    const float32 heat   = pilot( 0 )._boost.getValue();
    step( 5 );
    SW_EXPECT_NEAR( height, pilot( 0 )._position._y, kMechTolerance );
    SW_EXPECT_NEAR( heat + 30.0f * kMechStep * 5.0f, pilot( 0 )._boost.getValue(), 0.01f );

    _world->setInput( 0, MechInput{} );
    step( 60 );
    SW_EXPECT_EQUAL( SW_TRUE, pilot( 0 )._bGrounded );
    SW_EXPECT_NEAR( 0.0f, pilot( 0 )._position._y, kMechTolerance );
}

/**
 * @brief [MechArenaRulesTest] 변형은 속도와 무기 세트를 바꾸고 쿨다운 동안 다시 되지 않으며, 슬롯 상태는 형태마다 따로다
 */
SW_TEST_CASE_F( MechArenaRulesTest, TransformSwapsSpeedAndWeapons )
{
    SW_REQUIRE_TRUE( openDuel( "flyer", "gunner", 100.0f ) );
    const MechDef* pMech = pilot( 0 ).getMech();
    SW_EXPECT_EQUAL( 0, pMech->computeSlotOffset( 0 ) );
    SW_EXPECT_EQUAL( 1, pMech->computeSlotOffset( 1 ) );
    SW_EXPECT_EQUAL( 2, pMech->computeSlotCount() );
    SW_EXPECT_EQUAL( size_t( 2 ), pilot( 0 )._listWeaponState.size() );

    MechInput transform;
    transform.setDown( MechButton::Transform, true );
    transform._moveX      = 1.0f;
    _world->setInput( 0, transform );
    step( 1 );
    SW_EXPECT_EQUAL( 1, pilot( 0 )._mode );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Transformed ) );
    SW_EXPECT_NEAR( 20.0f, pilot( 0 )._velocity._x, kMechTolerance );

    _world->setInput( 0, MechInput{} );
    step( 1 );
    _world->setInput( 0, transform );
    step( 1 );
    SW_EXPECT_EQUAL( 1, pilot( 0 )._mode ); // 쿨다운 중
    _world->setInput( 0, MechInput{} );

    MechInput special;
    special.setDown( MechButton::Special, true );
    _world->setInput( 0, special );
    step( 1 );
    SW_EXPECT_EQUAL( size_t( 1 ), _world->getProjectiles().size() ); // 비행형의 슬롯이 나간다
    _world->setInput( 0, MechInput{} );

    step( 21 );
    _world->setInput( 0, transform );
    step( 1 );
    SW_EXPECT_EQUAL( 0, pilot( 0 )._mode );
}

/**
 * @brief [MechArenaRulesTest] 수동 스킬은 슬롯을 눌러 켜고 시간이 끝나면 꺼지며, 쿨다운 중에는 다시 켜지지 않는다. 배율은 받는 피해에 든다
 */
SW_TEST_CASE_F( MechArenaRulesTest, ManualSkillAppliesThenEndsAndCoolsDown )
{
    const hashed_string defense( "defense" );
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( addPilot( 0, float3{}, { hashed_string( "gunner" ) }, { hashed_string( "iron" ) } ) == 0 );
    SW_REQUIRE_TRUE( addPilot( 1, float3{ 0.0f, 0.0f, 100.0f }, { hashed_string( "gunner" ) } ) == 1 );
    _world->start();
    SW_EXPECT_NEAR( 1.0f, MechArenaSimulationTestAccess::computeModifier( *_world, 0, defense ), kMechTolerance );

    MechInput useSkill;
    useSkill._skillSlot = 0;
    _world->setInput( 0, useSkill );
    step( 1 );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::SkillStarted ) );
    SW_EXPECT_NEAR( 2.0f, MechArenaSimulationTestAccess::computeModifier( *_world, 0, defense ), kMechTolerance );
    _world->applyDamage( 1, 0, 10.0f, 0.0f, sw::Duration::zero() );
    SW_EXPECT_NEAR( 95.0f, pilot( 0 )._healthStateMachine.getHealth(), kMechTolerance );

    _world->setInput( 0, MechInput{} );
    step( 21 );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::SkillEnded ) );
    SW_EXPECT_NEAR( 1.0f, MechArenaSimulationTestAccess::computeModifier( *_world, 0, defense ), kMechTolerance );

    _world->setInput( 0, useSkill );
    step( 1 );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::SkillStarted ) );                                        // 쿨다운 중
    SW_EXPECT_NEAR( 1.0f, MechArenaSimulationTestAccess::computeModifier( *_world, 99, defense ), kMechTolerance ); // 없는 조종사는 보정이 없다
}

/**
 * @brief [MechArenaRulesTest] 체력 조건 스킬은 문턱 아래로 내려갈 때 켜져 주는 피해를 늘리고, 다운 스킬은 쓰러질 때 켜지며, 기체의 슬롯 수만큼만 쓴다
 */
SW_TEST_CASE_F( MechArenaRulesTest, TriggeredSkillsAndSlotLimit )
{
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( addPilot( 0, float3{}, { hashed_string( "gunner" ) }, { hashed_string( "rage" ), hashed_string( "revenge" ) } ) == 0 );
    SW_REQUIRE_TRUE( addPilot( 1, float3{ 0.0f, 0.0f, 100.0f }, { hashed_string( "gunner" ) } ) == 1 );
    SW_REQUIRE_TRUE( addPilot( 1, float3{ 0.0f, 0.0f, 100.0f }, { hashed_string( "flyer" ) }, { hashed_string( "iron" ), hashed_string( "rage" ) } ) == 2 );
    _world->start();

    _world->applyDamage( 1, 0, 40.0f, 0.0f, sw::Duration::zero() );
    SW_EXPECT_EQUAL( 0, countEvents( MechArenaEvent::Type::SkillStarted ) ); // 아직 문턱 위(0.6)
    _world->applyDamage( 1, 0, 20.0f, 0.0f, sw::Duration::zero() );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::SkillStarted ) );
    SW_EXPECT_NEAR( 2.0f, MechArenaSimulationTestAccess::computeModifier( *_world, 0, hashed_string( "attack" ) ), kMechTolerance );
    _world->applyDamage( 0, 1, 10.0f, 0.0f, sw::Duration::zero() );
    SW_EXPECT_NEAR( 80.0f, pilot( 1 )._healthStateMachine.getHealth(), kMechTolerance ); // 10 x 2

    _world->applyDamage( 1, 0, 1.0f, 100.0f, sw::Duration::zero() );
    SW_EXPECT_EQUAL( 2, countEvents( MechArenaEvent::Type::SkillStarted ) ); // 다운 스킬
    SW_EXPECT_NEAR( 2.0f, MechArenaSimulationTestAccess::computeModifier( *_world, 0, hashed_string( "speed" ) ), kMechTolerance );

    // 비행기는 슬롯이 하나라 둘째 스킬은 없는 것과 같다.
    _world->applyDamage( 0, 2, 40.0f, 0.0f, sw::Duration::zero() );
    SW_EXPECT_NEAR( 1.0f, MechArenaSimulationTestAccess::computeModifier( *_world, 2, hashed_string( "attack" ) ), kMechTolerance );
}

/**
 * @brief [MechArenaRulesTest] 격추되면 게이지에서 코스트가 빠지고 대기 뒤 스폰 지점에 가득 차서 돌아오며, 게이지가 바닥난 팀이 지고 판이 끝난다. 부활 스킬이 켜진다
 */
SW_TEST_CASE_F( MechArenaRulesTest, GaugeRespawnsThenEndsTheMatch )
{
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( addPilot( 0, float3{}, { hashed_string( "gunner" ) } ) == 0 );
    SW_REQUIRE_TRUE( addPilot( 1, float3{ 0.0f, 0.0f, 10.0f }, { hashed_string( "gunner" ) }, { hashed_string( "reborn" ) } ) == 1 );
    _world->start();
    SW_EXPECT_EQUAL( 600, _world->getTeamGauge( 1 ) ); // 첫 기체의 코스트 x 2

    _world->teleport( 1, float3{ 3.0f, 0.0f, 10.0f } );
    kill( 0, 1 );
    SW_EXPECT_TRUE( pilot( 1 )._state == MechPilotState::Destroyed );
    SW_EXPECT_EQUAL( 300, _world->getTeamGauge( 1 ) );
    SW_EXPECT_EQUAL( 1, pilot( 0 )._kills );
    SW_EXPECT_EQUAL( 1, pilot( 1 )._deaths );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Destroyed ) );
    _world->applyDamage( 0, 1, 10.0f, 0.0f, sw::Duration::zero() ); // 격추된 쪽은 맞지 않는다
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Hit ) );

    step( 12 );
    SW_EXPECT_TRUE( pilot( 1 )._state == MechPilotState::Active );
    SW_EXPECT_NEAR( 100.0f, pilot( 1 )._healthStateMachine.getHealth(), kMechTolerance );
    SW_EXPECT_NEAR( 0.0f, pilot( 1 )._position._x, kMechTolerance );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::Respawned ) );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::SkillStarted ) );

    kill( 0, 1 );
    step( 1 );
    SW_EXPECT_TRUE( _world->isMatchEnded() );
    SW_EXPECT_TRUE( _world->getMatch().getWinningTeam() == 0 );
    SW_EXPECT_TRUE( pilot( 0 )._state == MechPilotState::Retired );
    SW_EXPECT_TRUE( pilot( 1 )._state == MechPilotState::Retired );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::MatchEnded ) );
    const uint32 tick = getTick( *_world );
    step( 2 );
    SW_EXPECT_EQUAL( tick + 2, getTick( *_world ) ); // 걸음은 돌지만 아무도 움직이지 않는다
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::MatchEnded ) );
}

/**
 * @brief [MechArenaRulesTest] 시간 제한이 끝나면 남은 게이지가 많은 팀이 이기고, 같으면 무승부다
 */
SW_TEST_CASE_F( MechArenaRulesTest, TimeLimitComparesGauges )
{
    _settings._timeLimit = Duration::fromMilliseconds( 200 );
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    kill( 0, 1 );
    step( 6 );
    SW_EXPECT_TRUE( _world->isMatchEnded() );
    SW_EXPECT_TRUE( _world->getMatch().getWinningTeam() == 0 );

    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    _listEvent.clear();
    step( 6 );
    SW_EXPECT_TRUE( _world->isMatchEnded() );
    SW_EXPECT_FALSE( _world->getMatch().getWinningTeam().has_value() );
    // 무승부는 알림에서 팀이 없고, 와이어 칸(스냅샷)에서만 -1 이다
    SW_REQUIRE_EQUAL( 1, countEvents( MechArenaEvent::Type::MatchEnded ) );
    const MechArenaEvent* pEnded = findLastEvent( MechArenaEvent::Type::MatchEnded );
    SW_REQUIRE_TRUE( pEnded != nullptr );
    SW_EXPECT_FALSE( pEnded->_other.has_value() );
    MechArenaSnapshot snapshot;
    _world->makeSnapshot( snapshot );
    SW_EXPECT_EQUAL( kNoTeam, snapshot._winningTeam );
}

/**
 * @brief [MechArenaRulesTest] 셋 이상의 판에서 게이지가 바닥난 팀은 판이 끝나지 않아도 내려간다. 결함: 남은 조종사가 계속 싸우고 격추된 조종사는 오지 않을 부활을 기다렸다
 */
SW_TEST_CASE_F( MechArenaRulesTest, EliminatedTeamRetiresWhileTheMatchGoesOn )
{
    _settings._teamGauge = 300;
    SW_REQUIRE_TRUE( open() );
    const int32 teamC = _world->addTeam( hashed_string( "C" ) );
    SW_REQUIRE_TRUE( addPilot( 0, float3{}, { hashed_string( "gunner" ) } ) == 0 );
    SW_REQUIRE_TRUE( addPilot( 1, float3{ 0.0f, 0.0f, 50.0f }, { hashed_string( "gunner" ) } ) == 1 );
    SW_REQUIRE_TRUE( addPilot( teamC, float3{ 50.0f, 0.0f, 0.0f }, { hashed_string( "gunner" ) } ) == 2 );
    SW_REQUIRE_TRUE( addPilot( teamC, float3{ -50.0f, 0.0f, 0.0f }, { hashed_string( "gunner" ) } ) == 3 );
    _world->start();

    kill( 0, 2 );
    step( 1 );
    SW_EXPECT_FALSE( _world->isMatchEnded() );
    SW_EXPECT_TRUE( pilot( 0 )._state == MechPilotState::Active );
    SW_EXPECT_TRUE( pilot( 1 )._state == MechPilotState::Active );
    SW_EXPECT_TRUE( pilot( 2 )._state == MechPilotState::Retired );
    SW_EXPECT_TRUE( pilot( 3 )._state == MechPilotState::Retired );
    _world->applyDamage( 0, 3, 10.0f, 0.0f, sw::Duration::zero() );
    SW_EXPECT_NEAR( 100.0f, pilot( 3 )._healthStateMachine.getHealth(), kMechTolerance );
}

/**
 * @brief [MechArenaRulesTest] 기체 교체는 격추된 동안만, 있는 슬롯만, 남은 게이지 안의 코스트만 받고 다음 출격에 장착한다.
 *        결함: 교체 즉시 지금 슬롯이 바뀌어, 무기 목록은 옛 기체인 채 스냅샷이 새 기체의 슬롯 번호로 목록 밖을 읽었다
 */
SW_TEST_CASE_F( MechArenaRulesTest, MechSwapWaitsForTheNextSortie )
{
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( addPilot( 0, float3{}, { hashed_string( "sniper" ), hashed_string( "gunner" ), hashed_string( "heavy" ) } ) == 0 );
    SW_REQUIRE_TRUE( addPilot( 1, float3{ 0.0f, 0.0f, 10.0f }, { hashed_string( "gunner" ) } ) == 1 );
    _world->start();
    SW_EXPECT_EQUAL( 600, _world->getTeamGauge( 0 ) ); // 첫 기체(sniper) 코스트 x 2
    SW_EXPECT_TRUE( _world->requestMechSwap( 0, 1 ) == MechSwapResult::NotDestroyed );
    SW_EXPECT_TRUE( _world->requestMechSwap( 99, 1 ) == MechSwapResult::InvalidSlot );

    kill( 1, 0 );
    SW_EXPECT_EQUAL( 300, _world->getTeamGauge( 0 ) );
    SW_EXPECT_TRUE( _world->requestMechSwap( 0, 9 ) == MechSwapResult::InvalidSlot );
    SW_EXPECT_TRUE( _world->requestMechSwap( 0, -1 ) == MechSwapResult::InvalidSlot );
    SW_EXPECT_TRUE( _world->requestMechSwap( 0, 2 ) == MechSwapResult::OverCost ); // 900 > 남은 300
    SW_EXPECT_TRUE( _world->requestMechSwap( 0, 1 ) == MechSwapResult::Ok );
    SW_EXPECT_EQUAL( 1, countEvents( MechArenaEvent::Type::MechSwapped ) );
    SW_EXPECT_EQUAL( 0, pilot( 0 )._deckIndex );
    SW_EXPECT_EQUAL( 1, pilot( 0 )._nextDeckIndex );

    MechArenaSnapshot snapshot;
    _world->makeSnapshot( snapshot ); // 옛 기체에는 무기가 없고 새 기체의 0 번은 주무기다
    SW_REQUIRE_EQUAL( size_t( 2 ), snapshot._listPilot.size() );
    SW_EXPECT_EQUAL( _mechs.findMechIndex( hashed_string( "sniper" ) ).value(), snapshot._listPilot[0]._mechIndex );
    SW_EXPECT_EQUAL( 0, snapshot._listPilot[0]._magazineAmmo );

    const vector<uint8> listSaved = StateBytesTestUtil::computeStateBytes( *_world );
    SW_EXPECT_TRUE( readInFreshWorld( listSaved ) ); // 교체를 기다리는 상태도 읽힌다

    step( 12 );
    SW_EXPECT_TRUE( pilot( 0 )._state == MechPilotState::Active );
    SW_EXPECT_EQUAL( 1, pilot( 0 )._deckIndex );
    SW_EXPECT_TRUE( pilot( 0 ).getMech()->_id == hashed_string( "gunner" ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), pilot( 0 )._listWeaponState.size() );
    SW_EXPECT_EQUAL( 3, pilot( 0 )._listWeaponState[0].getMagazineAmmo() );

    kill( 1, 0 ); // 바뀐 기체의 코스트가 빠진다. 게이지가 바닥나 팀이 진다
    SW_EXPECT_EQUAL( 0, _world->getMatch().findTeam( 0 )->_costPool );
    step( 1 );
    SW_EXPECT_TRUE( _world->getMatch().getWinningTeam() == 1 );
}

/**
 * @brief [MechArenaRulesTest] 시작 전에는 시간도 피해도 들어가지 않고, 없는 조종사는 무시하며, 시작은 한 번이다
 */
SW_TEST_CASE_F( MechArenaRulesTest, NothingRunsBeforeStartAndUnknownPilotsAreIgnored )
{
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( addPilot( 0, float3{}, { hashed_string( "gunner" ) } ) == 0 );
    SW_REQUIRE_TRUE( addPilot( 1, float3{ 0.0f, 0.0f, 10.0f }, { hashed_string( "gunner" ) } ) == 1 );
    _world->update( GameSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( uint32( 0 ), getTick( *_world ) );
    kill( 0, 1 );
    SW_EXPECT_NEAR( 100.0f, pilot( 1 )._healthStateMachine.getHealth(), kMechTolerance );
    SW_EXPECT_TRUE( pilot( 1 )._state == MechPilotState::Waiting );

    _world->start();
    _world->start();
    SW_EXPECT_EQUAL( 2, _world->getMatch().getTeamCount() );
    SW_EXPECT_EQUAL( 2, _world->getMatch().getParticipantCount() );
    SW_EXPECT_TRUE( pilot( 0 )._state == MechPilotState::Active );
    SW_EXPECT_FALSE( addPilot( 0, float3{}, { hashed_string( "gunner" ) } ).has_value() ); // 시작 뒤

    SW_EXPECT_NULL( _world->findPilot( 99 ) );
    SW_EXPECT_NULL( _world->findPilot( -1 ) );
    _world->setInput( 99, MechInput{} );
    _world->teleport( 99, float3{} );
    _world->applyDamage( 0, 99, 10.0f, 0.0f, sw::Duration::zero() );
    SW_EXPECT_EQUAL( 0, _world->getTeamGauge( 99 ) );
    SW_EXPECT_EQUAL( 0, countEvents( MechArenaEvent::Type::Hit ) );
}

/**
 * @brief [MechArenaRulesTest] 빈 덱 · 모르는 기체 · 스킬 · 팀, 코스트 초과, 없는 무기 · 기술을 가리키는 슬롯은 거절한다. 결함: 모르는 스킬은 말없이 빠져 뒤 스킬의 슬롯이 당겨졌고, 없는 무기 슬롯은 쏴도 아무 일이 없었다
 */
SW_TEST_CASE_F( MechArenaRulesTest, BrokenPilotConfigsAreRefused )
{
    SW_EXPECT_LOG( "MechArenaSimulation.MechSlotMissingData" );
    SW_REQUIRE_TRUE( open() );
    SW_EXPECT_FALSE( addPilot( 0, float3{}, {} ).has_value() );
    SW_EXPECT_FALSE( addPilot( 0, float3{}, { hashed_string( "none" ) } ).has_value() );
    SW_EXPECT_FALSE( addPilot( 5, float3{}, { hashed_string( "gunner" ) } ).has_value() );
    SW_EXPECT_FALSE( addPilot( -1, float3{}, { hashed_string( "gunner" ) } ).has_value() );
    SW_EXPECT_FALSE( addPilot( 0, float3{}, { hashed_string( "gunner" ) }, { hashed_string( "none" ) } ).has_value() );
    SW_EXPECT_FALSE( addPilot( 0, float3{}, { hashed_string( "heavy" ), hashed_string( "heavy" ), hashed_string( "heavy" ) } ).has_value() ); // 2700 > 2000
    SW_EXPECT_FALSE( addPilot( 0, float3{}, { hashed_string( "gunner" ), hashed_string( "ghostgun" ) } ).has_value() );                       // 덱 뒤의 기체도 본다
    SW_EXPECT_FALSE( addPilot( 0, float3{}, { hashed_string( "ghostmove" ) } ).has_value() );
    SW_EXPECT_FALSE( addPilot( 0, float3{}, { hashed_string( "nomoves" ) } ).has_value() );
    SW_EXPECT_FALSE( addPilot( 0, float3{}, { hashed_string( "ghostspecial" ) } ).has_value() ); // 특수기의 탄이 탄 카탈로그에 없다
    SW_EXPECT_FALSE( addPilot( 0, float3{}, { hashed_string( "flatspecial" ) } ).has_value() );  // 특수기의 탄에 사거리가 없다
    SW_EXPECT_EQUAL( 0, _world->getPilotCount() );

    static_assert( std::is_default_constructible_v<MechArenaSimulation> == false, "카탈로그 없는 판은 만들 수 없다" );
}

/**
 * @brief [MechArenaRulesTest] 범위 밖 설정은 오류로 거절하고 판을 그대로 둔다
 */
SW_TEST_CASE_F( MechArenaRulesTest, BrokenSettingsAreRefused )
{
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    MechArenaRules broken;
    broken._fixedStep = 0.0f;
    SW_EXPECT_FALSE( makeWorld( broken ).has_value() );
    SW_EXPECT_EQUAL( 2, _world->getPilotCount() );
}

/**
 * @brief [MechArenaRulesTest] 스냅샷은 판 단계 · 게이지 · 조종사 · 탄을 그대로 옮긴다
 */
SW_TEST_CASE_F( MechArenaRulesTest, SnapshotMirrorsTheWorld )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    MechInput input;
    input.setDown( MechButton::Special, true );
    input.setDown( MechButton::Fire, true );
    _world->setInput( 0, input );
    step( 1 );

    MechArenaSnapshot snapshot;
    _world->makeSnapshot( snapshot );
    SW_EXPECT_EQUAL( getTick( *_world ), snapshot._tick );
    SW_EXPECT_TRUE( snapshot._phase == MatchPhase::InProgress );
    SW_REQUIRE_EQUAL( size_t( 2 ), snapshot._listTeamGauge.size() );
    SW_EXPECT_EQUAL( 600, snapshot._listTeamGauge[0] );
    SW_REQUIRE_EQUAL( size_t( 2 ), snapshot._listPilot.size() );
    SW_EXPECT_NEAR( 90.0f, snapshot._listPilot[1]._health, kMechTolerance );
    SW_EXPECT_EQUAL( 2, snapshot._listPilot[0]._magazineAmmo );
    SW_EXPECT_EQUAL( 1, snapshot._listPilot[0]._lockTarget );
    SW_REQUIRE_EQUAL( size_t( 1 ), snapshot._listProjectile.size() );
    SW_EXPECT_EQUAL( 0, snapshot._listProjectile[0]._owner );
}

/** @brief [MechArenaSnapshotTest] 탄 · 조종사 · 기체 번호는 콘텐츠와 함께 늘어난다 — 옛 상한(255)을 넘는 스냅샷이 그대로 오간다 */
SW_TEST_CASE( MechArenaSnapshotTest, CountsPastTheOldCapRoundTrip )
{
    MechArenaSnapshot snapshot;
    snapshot._listTeamGauge.resize( 300 );
    snapshot._listPilot.resize( 300 );
    snapshot._listPilot.back()._mechIndex    = 1000;
    snapshot._listPilot.back()._magazineAmmo = 5000;
    snapshot._listPilot.back()._lockTarget   = 299;
    snapshot._listProjectile.resize( 2000 );
    snapshot._listProjectile.back()._owner = 299;
    test::NetBodyTestUtil::expectPayloadRoundTrips( snapshot );
}

/**
 * @brief [MechArenaRulesTest] 상태 왕복은 탄 · 근접 · 쿨다운까지 이어져 같은 입력이면 같은 바이트가 나온다. 판이 끝난 상태도 읽힌다. 결함: 판이 끝나면 근접 슬롯이 남았다
 */
SW_TEST_CASE_F( MechArenaRulesTest, StateRoundTripContinuesIdentically )
{
    _settings._gaugeScale = 1.0f;
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner", 3.0f ) );
    MechInput input;
    input.setDown( MechButton::Special, true );
    _world->setInput( 0, input );
    step( 1 );
    input.setDown( MechButton::Special, false );
    input.setDown( MechButton::Melee, true );
    _world->setInput( 0, input );
    _world->setInput( 1, input );
    step( 1 );
    SW_REQUIRE_TRUE( pilot( 0 )._comboStage == 0 );

    const vector<uint8> listSaved = StateBytesTestUtil::computeStateBytes( *_world );
    optional<MechArenaSimulation> restored = makeWorld( _settings );
    SW_REQUIRE_TRUE( restored.has_value() );
    Archive reading( listSaved.data(), listSaved.size() );
    SW_REQUIRE_TRUE( restored->readState( reading ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::computeStateBytes( *restored ) == listSaved );

    for ( int32 frame = 0; frame < 30; ++frame )
    {
        restored->update( GameSeconds{ kMechStep } );
    }
    step( 30 );
    SW_EXPECT_TRUE( StateBytesTestUtil::computeStateBytes( *restored ) == StateBytesTestUtil::computeStateBytes( *_world ) );

    // 근접 중에 판이 끝난다.
    _world->setInput( 0, MechInput{} );
    step( 1 );
    _world->setInput( 0, input );
    step( 1 );
    SW_REQUIRE_TRUE( pilot( 0 )._comboStage >= 0 );
    kill( 0, 1 );
    step( 1 );
    SW_REQUIRE_TRUE( _world->isMatchEnded() );
    SW_EXPECT_TRUE( readInFreshWorld( StateBytesTestUtil::computeStateBytes( *_world ) ) );
}

/**
 * @brief [MechArenaRulesTest] 결함: 판의 씨앗을 싣지 않아, 다른 씨앗으로 연 판(서버 월드는 열 때마다 난수)에 읽으면 씨앗이 그 판의 것으로 남아 기체를 바꿀 때 든 총의 퍼짐이 갈렸다.
 *        씨앗을 싣는다 — 다른 씨앗으로 연 판에 읽어 다시 쓰면 같은 바이트다
 */
SW_TEST_CASE_F( MechArenaRulesTest, StateCarriesTheSeed )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner", 3.0f ) );
    step( 1 );
    const vector<uint8> listSaved = StateBytesTestUtil::computeStateBytes( *_world );
    MechArenaRules      other     = _settings;
    other._seed                   = _settings._seed + 1u;
    optional<MechArenaSimulation> restored = makeWorld( other );
    SW_REQUIRE_TRUE( restored.has_value() );
    Archive reading( listSaved.data(), listSaved.size() );
    SW_REQUIRE_TRUE( restored->readState( reading ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::computeStateBytes( *restored ) == listSaved );
}

/**
 * @brief [MechArenaRulesTest] 잘렸거나, 머리가 범위 밖인 바이트는 거절하고 상태를 바꾸지 않는다
 */
SW_TEST_CASE_F( MechArenaRulesTest, CraftedHeadIsRefused )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    const size_t        head     = computePilotHead();
    const vector<uint8> listByte = StateBytesTestUtil::computeStateBytes( *_world );
    SW_REQUIRE_TRUE( readInFreshWorld( listByte ) );

    Archive cut( listByte.data(), listByte.size() / 2 );
    SW_EXPECT_FALSE( _world->readState( cut ) );
    SW_EXPECT_EQUAL( 2, _world->getPilotCount() );

    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldTeam, 1 ) ); // 참가자의 팀과 다르다
    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldTeam, 5 ) );
    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldDeck, 1 ) ); // 덱이 하나다
    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldDeck, -1 ) );
    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldNextDeck, 1 ) );
    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldMode, 1 ) ); // 형태가 하나다
    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldKills, -1 ) );
    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldDeaths, -1 ) );
    SW_EXPECT_FALSE( readPatched<uint8>( head + kMechFieldState, 5 ) );
    SW_EXPECT_FALSE( readPatched<uint8>( head + kMechFieldState, static_cast<uint8>( MechPilotState::Destroyed ) ) ); // 살아 있는데 격추됐다
    SW_EXPECT_FALSE( readPatched<uint8>( head + kMechFieldGrounded, 2 ) );
}

/**
 * @brief [MechArenaRulesTest] 근접 슬롯 · 단 · 타임라인이 어긋난 바이트는 거절한다. 결함: 콤보 중인데 슬롯이 −1 이거나 지금 형태 밖이면 `stepMelee` 가 무기 목록 밖을 읽었다
 */
SW_TEST_CASE_F( MechArenaRulesTest, CraftedMeleeStateIsRefused )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    const size_t head = computePilotHead();
    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldCombo, 0 ) ); // 콤보인데 슬롯이 없다
    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldCombo, -2 ) );
    SW_EXPECT_FALSE( readPatched<int32>( head + kMechFieldMeleeSlot, 2 ) ); // 콤보가 아닌데 슬롯이 있다

    MechInput melee;
    melee.setDown( MechButton::Melee, true );
    _world->setInput( 0, melee );
    step( 1 );
    SW_REQUIRE_EQUAL( 2, pilot( 0 )._meleeSlot );
    SW_EXPECT_TRUE( readInFreshWorld( StateBytesTestUtil::computeStateBytes( *_world ) ) );
    const size_t headMelee = computePilotHead();
    SW_EXPECT_FALSE( readPatched<int32>( headMelee + kMechFieldMeleeSlot, 99 ) ); // 무기 밖
    SW_EXPECT_FALSE( readPatched<int32>( headMelee + kMechFieldMeleeSlot, 0 ) );  // 주무기 슬롯
    SW_EXPECT_FALSE( readPatched<int32>( headMelee + kMechFieldCombo, 2 ) );      // 기술이 둘이다
    SW_EXPECT_FALSE( readPatched<int32>( headMelee + kMechFieldCombo, -1 ) );     // 타임라인이 도는데 콤보가 아니다
}

/**
 * @brief [MechArenaRulesTest] 참가자 번호와 록온 대상이 판 밖이면 거절한다. 결함: 받아서 격추 보고가 없는 참가자로 갔다
 */
SW_TEST_CASE_F( MechArenaRulesTest, CraftedReferencesAreRefused )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    const size_t head        = computePilotHead();
    const size_t participant = head + kMechFieldParticipant;
    SW_EXPECT_FALSE( readPatched<uint32>( participant, 0 ) ); // 시작한 판인데 참가자가 없다
    SW_EXPECT_FALSE( readPatched<uint32>( participant, 2 ) ); // 덱은 하나다
    SW_EXPECT_FALSE( readPatched<int32>( participant + 4, 99 ) );
    SW_EXPECT_FALSE( readPatched<int32>( participant + 4, -1 ) );
    SW_EXPECT_FALSE( readPatched<int32>( participant + 4, 1 ) ); // 다른 팀의 참가자

    const size_t lockOn = computeLockOnOffset();
    SW_EXPECT_TRUE( readPatched<uint64>( lockOn, 2 ) );
    SW_EXPECT_FALSE( readPatched<uint64>( lockOn, 3 ) ); // 조종사는 둘이다
}

/**
 * @brief [MechArenaRulesTest] 탄의 번호 · 수치가 범위 밖이면 거절한다. 결함: 탄속 0 이나 음수 수치를 받았다(날지 않는 탄이 영원히 남았다). 반응은 슬롯을 가리키므로 없는 슬롯 번호도 거절한다
 */
SW_TEST_CASE_F( MechArenaRulesTest, CraftedProjectileIsRefused )
{
    SW_REQUIRE_TRUE( openDuel( "gunner", "gunner" ) );
    MechInput special;
    special.setDown( MechButton::Special, true );
    _world->setInput( 0, special );
    step( 1 );
    SW_REQUIRE_EQUAL( size_t( 1 ), _world->getProjectiles().size() );
    const size_t projectile = StateBytesTestUtil::computeReflectedBytes( *_world ) - kMechProjectileSize; // 탄은 반사 본문의 끝 칸이다
    SW_REQUIRE_TRUE( readInFreshWorld( StateBytesTestUtil::computeStateBytes( *_world ) ) );
    SW_EXPECT_FALSE( readPatched<float3>( projectile + kMechProjectileVelocity, float3{} ) ); // 날지 않는 탄
    SW_EXPECT_FALSE( readPatched<float32>( projectile + kMechProjectileRange, 0.0f ) );
    SW_EXPECT_FALSE( readPatched<float32>( projectile + kMechProjectileRange, -1.0f ) );
    SW_EXPECT_FALSE( readPatched<float32>( projectile + kMechProjectileRestitution, 2.0f ) );
    SW_EXPECT_FALSE( readPatched<uint32>( projectile + kMechProjectilePayload, 99999u ) ); // 없는 기체 · 슬롯
    SW_EXPECT_FALSE( readPatched<uint32>( projectile + kMechProjectilePayload, 2u ) );     // 근접 슬롯은 탄을 쏘지 않는다
    SW_EXPECT_FALSE( readPatched<int32>( projectile + kMechProjectileOwner, 2 ) );
    SW_EXPECT_FALSE( readPatched<uint8>( projectile + kMechProjectileSize - 1, 9 ) ); // 깃발
}

/**
 * @brief [MechArenaTest] 카탈로그는 분류 보정 · 코스트 상한 · 형태 · 무기 슬롯 · 스킬 · 기본 형태를 읽는다
 */
SW_TEST_CASE( MechArenaTest, CatalogReadsMechsAndSkills )
{
    MechCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kMechCatalogXML, "MechArenaTest" ) );
    SW_EXPECT_EQUAL( 2000, catalog.getDeckCostLimit() );
    SW_EXPECT_NEAR( 2.0f, catalog.getClassModifier( MechRangeClass::Near ).getScale( hashed_string( "melee" ) ), kMechTolerance );
    SW_EXPECT_NEAR( 1.0f, catalog.getClassModifier( MechRangeClass::Mid ).getScale( hashed_string( "melee" ) ), kMechTolerance ); // 없는 보정은 1

    const MechDef* pGunner = catalog.findMech( hashed_string( "gunner" ) );
    SW_REQUIRE_NOT_NULL( pGunner );
    SW_EXPECT_EQUAL( 300, pGunner->_cost );
    SW_EXPECT_TRUE( pGunner->_rangeClass == MechRangeClass::Mid );
    SW_REQUIRE_EQUAL( size_t( 1 ), pGunner->_listMode.size() ); // <Mode> 없이 무기를 달면 형태 하나다
    SW_EXPECT_TRUE( pGunner->_listMode[0]._id == hashed_string( "default" ) );
    const vector<MechWeaponSlotDef>& listWeapon = pGunner->_listMode[0]._listWeapon;
    SW_REQUIRE_EQUAL( size_t( 3 ), listWeapon.size() );
    SW_EXPECT_TRUE( listWeapon[1]._type == MechWeaponType::Special );
    SW_EXPECT_TRUE( listWeapon[1]._projectileID.key() == hashed_string( "missile" ) );
    SW_EXPECT_TRUE( listWeapon[2]._combo.key() == hashed_string( "saber" ) );

    const MechDef* pFlyer = catalog.findMech( hashed_string( "flyer" ) );
    SW_REQUIRE_NOT_NULL( pFlyer );
    SW_REQUIRE_EQUAL( size_t( 2 ), pFlyer->_listMode.size() );
    SW_EXPECT_NEAR( 20.0f, pFlyer->_listMode[1]._speed, kMechTolerance );

    const MechSkillDef* pSkill = catalog.findSkill( hashed_string( "rage" ) );
    SW_REQUIRE_NOT_NULL( pSkill );
    SW_EXPECT_TRUE( pSkill->_trigger == MechSkillTrigger::HealthBelow );
    SW_EXPECT_NEAR( 2.0f, pSkill->_modifier.getScale( hashed_string( "attack" ) ), kMechTolerance );

    SW_EXPECT_NULL( catalog.findMech( hashed_string( "none" ) ) );
    SW_EXPECT_FALSE( catalog.findMechIndex( hashed_string( "none" ) ).has_value() );
}

/**
 * @brief [MechArenaTest] 범위 없는 근접 · 탄 없는 특수기, 형태와 섞인 속도, 형태 밖 무기, 모르는 원소 · 분류는 원소마다 오류를 남기고 파일째 거절한다(카탈로그는 전부 아니면 없음). 결함: 형태 밖 무기를 말없이 버렸다
 */
SW_TEST_CASE( MechArenaTest, CatalogRefusesBrokenElements )
{
    SW_EXPECT_LOG( "MechCatalog.WeaponIdTypeMelee" );
    SW_EXPECT_LOG( "MechCatalog.SpecialNeedsProjectile" );
    SW_EXPECT_LOG( "MechCatalog.MechIdErrorsNot" );
    SW_EXPECT_LOG( "MechCatalog.MechIdSpeedBelongs" );
    SW_EXPECT_LOG( "MechCatalog.MechWeaponOutsideMode" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" ); // 모르는 분류
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    MechCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MechCatalog>
  <Mech id="good" name="Good" lockOnBreak="1.2"/>
  <Mech id="norange" name="A" lockOnBreak="1.2"><Weapon id="x" type="Melee" combo="m"/></Mech>
  <Mech id="noprojectile" name="D" lockOnBreak="1.2"><Weapon id="x" type="Special" cooldown="1"/></Mech>
  <Mech id="speedy" name="B" speed="3" lockOnBreak="1.2"><Mode id="ms"/></Mech>
  <Mech id="mixed" name="C" lockOnBreak="1.2"><Mode id="ms"/><Weapon id="x" type="Shot"/></Mech>
  <Class id="Space"><Modifier melee="2"/></Class>
  <Pilot id="who"/>
</MechCatalog>)",
                                                   "MechArenaTest" ) );
    SW_EXPECT_TRUE( catalog.getMechs().empty() );
}

/** @brief [MechArenaTest] 분류 · 스킬이 저마다 읽는 보정 밖의 이름은 파일째 거절한다. 배율 1 로 읽혀 말없이 듣지 않던 보정이다 */
SW_TEST_CASE( MechArenaTest, CatalogRefusesUnknownModifiers )
{
    SW_EXPECT_LOG( "StatBlock.UnknownName" );
    MechCatalog classCatalog;
    SW_EXPECT_FALSE( classCatalog.loadFromDetachedText( R"(<MechCatalog><Mech id="a" name="A" lockOnBreak="1.2"/><Class id="Near"><Modifier attack="1.2"/></Class></MechCatalog>)", "MechArenaTest" ) ); // 공격은 스킬의 보정이다
    MechCatalog skillCatalog;
    SW_EXPECT_FALSE( skillCatalog.loadFromDetachedText( R"(<MechCatalog><Mech id="a" name="A" lockOnBreak="1.2"/><Skill id="s"><Stats melee="1.2"/></Skill></MechCatalog>)", "MechArenaTest" ) );
}

/**
 * @brief [MechArenaTest] 겹친 기체 · 스킬 id 는 오류이고 파일째 거절한다(카탈로그는 전부 아니면 없음). 결함: 말없이 앞 정의를 덮어썼다(주석은 "뒤의 것을 버린다")
 */
SW_TEST_CASE( MechArenaTest, CatalogRefusesDuplicateIDs )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    MechCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MechCatalog>
  <Mech id="a" name="First" cost="100" lockOnBreak="1.2"/>
  <Mech id="a" name="Second" cost="200" lockOnBreak="1.2"/>
  <Skill id="s" duration="1"/>
  <Skill id="s" duration="2"/>
</MechCatalog>)",
                                                   "MechArenaTest" ) );
    SW_EXPECT_TRUE( catalog.getMechs().empty() );
    SW_EXPECT_TRUE( catalog.findSkill( "s" ) == nullptr );

    SW_EXPECT_LOG( "MechCatalog.DuplicateClass" );
    MechCatalog classCatalog;
    SW_EXPECT_FALSE( classCatalog.loadFromDetachedText( R"(<MechCatalog><Class id="Near"><Modifier melee="2"/></Class><Class id="Near"><Modifier melee="3"/></Class></MechCatalog>)", "MechArenaTest" ) );
}

/**
 * @brief [MechArenaTest] 루트 속성이 틀리면 파일을 읽지 않는다. 결함: 코스트 상한이 제한 없음으로 남은 채 기체를 읽었다
 */
SW_TEST_CASE( MechArenaTest, CatalogRefusesBrokenRoot )
{
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    MechCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MechCatalog deckCostLimit="-1"><Mech id="a" name="A" lockOnBreak="1.2"/></MechCatalog>)", "MechArenaTest" ) );
    SW_EXPECT_TRUE( catalog.getMechs().empty() );
}

/** @brief [MechArenaTest] 스킬 슬롯이 상태의 켜짐 마스크 비트 수를 넘는 기체는 읽기에서 거절한다 — 넘는 슬롯의 켜짐이 말없이 빠졌다 */
SW_TEST_CASE( MechArenaTest, CatalogRefusesMoreSkillSlotsThanTheStateCarries )
{
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "MechCatalog.MechIdErrorsNot" );
    MechCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MechCatalog><Mech id="a" name="A" skillSlots="33" lockOnBreak="1.2"/></MechCatalog>)", "MechArenaTest" ) );
}

/**
 * @brief [MechArenaRulesTest] 결정성: 사격 · 특수기 · 근접 · 대시 · 변형 · 스킬을 걸음 번호로 넣으면 두 판의 상태 바이트가 같고, 중간 세이브를 읽어 이어 돌려도 같다
 */
SW_TEST_CASE_F( MechArenaRulesTest, WorldDeterminism )
{
    const auto makeRig = [this]() -> unique_ptr<MechArenaSimulation>
    {
        optional<MechArenaSimulation> made = makeWorld( _settings );
        if ( made.has_value() == false )
            return nullptr;
        unique_ptr<MechArenaSimulation> pWorld = make_unique<MechArenaSimulation>( std::move( *made ) );
        MechArenaSimulation&            world  = *pWorld;
        (void)world.addTeam( hashed_string( "A" ) );
        (void)world.addTeam( hashed_string( "B" ) );
        MechPilotDesc gunner;
        gunner._listMechID = { hashed_string( "gunner" ) };
        gunner._team       = 0;
        MechPilotDesc flyer;
        flyer._listMechID    = { hashed_string( "flyer" ) };
        flyer._listSkillID   = { hashed_string( "iron" ) };
        flyer._spawnPosition = float3{ 0.0f, 0.0f, 8.0f };
        flyer._team          = 1;
        if ( world.addPilot( gunner ) != 0 || world.addPilot( flyer ) != 1 )
            return nullptr;
        world.start();
        return pWorld;
    };
    const auto step = []( MechArenaSimulation& world, int32 stepIndex )
    {
        MechInput input0;
        input0._moveX    = stepIndex % 30 < 15 ? 0.5f : -0.5f;
        input0.setDown( MechButton::Fire, stepIndex % 3 == 0 );
        input0.setDown( MechButton::Special, stepIndex % 20 == 5 );
        input0.setDown( MechButton::Melee, stepIndex % 30 == 10 );
        input0.setDown( MechButton::Dash, stepIndex % 25 == 0 );
        input0.setDown( MechButton::Jump, stepIndex % 40 == 20 );
        input0.setDown( MechButton::LockOn, stepIndex % 50 == 1 );
        MechInput input1;
        input1._moveZ      = stepIndex % 20 < 10 ? 0.7f : -0.7f;
        input1._skillSlot  = stepIndex % 60 == 7 ? 0 : constant::InvalidIndex::kInt32;
        input1.setDown( MechButton::Fire, stepIndex % 4 == 0 );
        input1.setDown( MechButton::Special, stepIndex % 4 == 2 );
        input1.setDown( MechButton::Transform, stepIndex % 45 == 30 );
        input1.setDown( MechButton::Hover, stepIndex % 40 > 30 );
        world.setInput( 0, input0 );
        world.setInput( 1, input1 );
        world.update( GameSeconds{ kMechStep } );
    };
    SW_EXPECT_TRUE( StateBytesTestUtil::isDeterministicMade<MechArenaSimulation>( makeRig, step, 240 ) );
}

/**
 * @brief [MechArenaTest] 버튼은 칸 하나(`_buttons`)다 — 눌린 순간을 쓰는 버튼만 앞 입력에서 합쳐지고 걸음 뒤에 비워지며, 사격 · 부유는 마지막 값이 이긴다
 * @details 앞에는 버튼 8 개가 칸 하나씩이라 버튼을 더할 때 칸 · 합치기 줄(또는 걸음 뒤의 복사 줄) · 상태 코덱의 줄을 따로 고쳤다.
 */
SW_TEST_CASE( MechArenaTest, ButtonsMergeTapsAndKeepHeldAsOneField )
{
    MechInput queued;
    queued.setDown( MechButton::Dash, true );
    queued.setDown( MechButton::Fire, true );
    queued._skillSlot = 2;
    MechInput latest;
    latest.setDown( MechButton::Hover, true );
    latest.mergeQueuedPresses( queued );
    SW_EXPECT_TRUE( latest.isDown( MechButton::Dash ) );  // 눌린 순간을 쓰는 버튼은 합친다
    SW_EXPECT_FALSE( latest.isDown( MechButton::Fire ) ); // 사격은 새 입력이 이긴다
    SW_EXPECT_TRUE( latest.isDown( MechButton::Hover ) );
    SW_EXPECT_EQUAL( 2, latest._skillSlot );
    SW_EXPECT_TRUE( latest.wasPressed( MechInput{}, MechButton::Dash ) );
    SW_EXPECT_FALSE( latest.wasPressed( latest, MechButton::Dash ) );

    latest.setDown( MechButton::Fire, true );
    latest.clearTaps();
    SW_EXPECT_FALSE( latest.isDown( MechButton::Dash ) );
    SW_EXPECT_TRUE( latest.isDown( MechButton::Fire ) && latest.isDown( MechButton::Hover ) );
    SW_EXPECT_TRUE( latest._skillSlot < 0 );
}

SW_TEST_FILE_END()
