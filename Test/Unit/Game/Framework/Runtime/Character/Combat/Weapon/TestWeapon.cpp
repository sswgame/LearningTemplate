#include "pch.h"

#include "Core/Math/Ray.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/DamageMath.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponHandling.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestWeapon )

// WeaponTest — 피해 공식(거리 감쇠 · 머리 · 방어)과 총 한 자루의 상태(연사 속도 · 재장전 · 반자동 · 소리 · 상태 왕복). 정의는 구조체로 직접 준다(nogpu).

using namespace sw;

namespace
{
    /** @struct ResolvedShotTestAccess @brief `ResolvedShot` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ResolvedShotTestAccess
    {
        static constexpr const utf8* kComputeFalloffScale = "computeFalloffScale";

        static float32 computeFalloffScale( const ResolvedShot& self, float32 distance ) { return test::ReflectedMethod<float32( float32 )>::call( self, kComputeFalloffScale, distance ); }
    };

    struct WeaponTestUtil
    {
        static WeaponDef makeRifle()
        {
            WeaponDef weapon;
            weapon._id             = hashed_string( "rifle" );
            weapon._projectileID   = CatalogKey<ProjectileDef>( hashed_string( "round" ) );
            weapon._fireInterval   = sw::Duration::fromSeconds( 0.1 );
            weapon._reloadTime     = sw::Duration::fromSeconds( 1 );
            weapon._magazineSize   = 5;
            weapon._maxReserveAmmo = 7;
            return weapon;
        }

        static ProjectileDef makeRound()
        {
            ProjectileDef round;
            round._id                 = hashed_string( "round" );
            round._damage             = 20.0f;
            round._falloffStart       = 10.0f;
            round._falloffEnd         = 30.0f;
            round._falloffMinScale    = 0.5f;
            round._headshotMultiplier = 2.0f;
            return round;
        }

        /** @brief @p seconds 동안 @p deltaTime 간격으로 방아쇠를 누르고 있어 쏜 발 수입니다. */
        static int32 holdTrigger( WeaponState& state, float32 seconds, float32 deltaTime )
        {
            const Ray         aim;
            WeaponState::Shot shot;
            int32             firedCount = 0;
            for ( int32 timeIndex = 0; static_cast<float32>( timeIndex ) * deltaTime < seconds; ++timeIndex )
            {
                const float32 time = static_cast<float32>( timeIndex ) * deltaTime;
                if ( state.pullTrigger( aim, time == 0.0f, shot ) == WeaponFireResult::Fired )
                    ++firedCount;
                state.update( GameSeconds{ deltaTime } );
            }
            return firedCount;
        }
    };
} // namespace

/**
 * @brief [WeaponTest] 감쇠 구간 안은 선형이고 밖은 양 끝 값이다. 머리는 배율, 방어는 고정 → 비율 순이며 최소 피해 아래로 내려가지 않는다
 */
SW_TEST_CASE( WeaponTest, DamageFormula )
{
    const ResolvedShot shot = ResolvedShot::resolve( WeaponTestUtil::makeRound(), {}, {} );
    SW_EXPECT_EQUAL( 1.0f, ResolvedShotTestAccess::computeFalloffScale( shot, 5.0f ) );
    SW_EXPECT_EQUAL( 0.75f, ResolvedShotTestAccess::computeFalloffScale( shot, 20.0f ) );
    SW_EXPECT_EQUAL( 0.5f, ResolvedShotTestAccess::computeFalloffScale( shot, 100.0f ) );
    SW_EXPECT_EQUAL( 15.0f, shot.computeDamage( 20.0f, false ) );
    SW_EXPECT_EQUAL( 30.0f, shot.computeDamage( 20.0f, true ) );

    SW_EXPECT_EQUAL( 12.0f, DamageMath::applyArmor( 20.0f, 5.0f, 0.2f, 1.0f ) ); // (20 - 5) × 0.8
    SW_EXPECT_EQUAL( 1.0f, DamageMath::applyArmor( 20.0f, 50.0f, 0.0f, 1.0f ) ); // 방어가 피해보다 커도 최소 피해
    SW_EXPECT_EQUAL( 0.5f, DamageMath::applyArmor( 0.5f, 50.0f, 0.0f, 1.0f ) );  // 최소 피해가 원래 피해보다 크면 원래 피해까지만
    SW_EXPECT_EQUAL( 0.0f, DamageMath::applyArmor( 0.0f, 0.0f, 0.0f, 1.0f ) );
}

/**
 * @brief [WeaponTest] 연사 속도는 프레임 간격과 무관하다 — 0.95 초 동안 60 fps 와 24 fps 가 같은 발 수(0, 0.1, …, 0.9 초의 10 발)
 */
SW_TEST_CASE( WeaponTest, FireRateIgnoresFrameRate )
{
    WeaponDef rifle       = WeaponTestUtil::makeRifle();
    rifle._magazineSize   = 100;
    rifle._maxReserveAmmo = 0;

    WeaponState fast;
    SW_REQUIRE_TRUE( fast.equip( rifle, WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );
    WeaponState slow;
    SW_REQUIRE_TRUE( slow.equip( rifle, WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );
    SW_EXPECT_EQUAL( 10, WeaponTestUtil::holdTrigger( fast, 0.95f, 1.0f / 60.0f ) );
    SW_EXPECT_EQUAL( 10, WeaponTestUtil::holdTrigger( slow, 0.95f, 1.0f / 24.0f ) );
}

/**
 * @brief [WeaponTest] 끊은 재장전은 탄을 옮기지 않고, 시간이 지나도 차지 않는다(무기 교체 캔슬)
 */
SW_TEST_CASE( WeaponTest, CancelledReloadMovesNothing )
{
    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( WeaponTestUtil::makeRifle(), WeaponTestUtil::makeRound(), 7, WorldSeed::makeFixed( 1u ) ) );
    const Ray         aim;
    WeaponState::Shot shot;
    SW_REQUIRE_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    SW_REQUIRE_TRUE( state.startReload() );
    state.cancelReload();
    SW_EXPECT_FALSE( state.isReloading() );
    state.update( GameSeconds{ 2.0f } );
    SW_EXPECT_EQUAL( 4, state.getMagazineAmmo() );
    SW_EXPECT_EQUAL( 7, state.getReserveAmmo() );
    SW_EXPECT_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
}

/**
 * @brief [WeaponTest] 빈 탄창으로 당기면 재장전을 시작하고, 끝나면 빈 만큼만 예비탄에서 옮긴다. 둘 다 비면 OutOfAmmo
 */
SW_TEST_CASE( WeaponTest, ReloadMovesOnlyWhatIsMissing )
{
    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( WeaponTestUtil::makeRifle(), WeaponTestUtil::makeRound(), 7, WorldSeed::makeFixed( 1u ) ) );
    const Ray         aim;
    WeaponState::Shot shot;
    for ( int32 shotIndex = 0; shotIndex < 5; ++shotIndex )
    {
        SW_REQUIRE_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
        state.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::EmptyMagazine );
    SW_EXPECT_TRUE( state.isReloading() );
    SW_EXPECT_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Reloading );
    state.update( GameSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( 5, state.getMagazineAmmo() );
    SW_EXPECT_EQUAL( 2, state.getReserveAmmo() );

    state.addReserveAmmo( 100 );
    SW_EXPECT_EQUAL( 7, state.getReserveAmmo() ); // 상한(`_maxReserveAmmo`)
    SW_EXPECT_FALSE( state.startReload() );       // 탄창이 차 있다

    WeaponState empty;
    WeaponDef   oneShot   = WeaponTestUtil::makeRifle();
    oneShot._magazineSize = 1;
    SW_REQUIRE_TRUE( empty.equip( oneShot, WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );
    SW_REQUIRE_TRUE( empty.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    empty.update( GameSeconds{ 0.2f } );
    SW_EXPECT_TRUE( empty.pullTrigger( aim, true, shot ) == WeaponFireResult::OutOfAmmo );
}

/**
 * @brief [WeaponTest] 반자동은 누를 때마다 한 발이고, 산탄은 알마다 광선 하나다
 */
SW_TEST_CASE( WeaponTest, SemiAutoAndPellets )
{
    WeaponDef shotgun    = WeaponTestUtil::makeRifle();
    shotgun._bAutomatic  = SW_FALSE;
    shotgun._pelletCount = 8;
    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( shotgun, WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );
    const Ray         aim;
    WeaponState::Shot shot;
    SW_REQUIRE_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    SW_EXPECT_EQUAL( size_t( 8 ), shot._listRay.size() );
    state.update( GameSeconds{ 1.0f } );
    SW_EXPECT_TRUE( state.pullTrigger( aim, false, shot ) == WeaponFireResult::SemiAutoHeld );
    SW_EXPECT_TRUE( shot._listRay.empty() );
}

/**
 * @brief [WeaponTest] 상태를 쓰고 읽은 총은 다음 발의 퍼짐 방향까지 같다(난수 상태를 함께 담는다). 다른 무기 · 다른 탄의 상태는 읽지 않고, 정의가 없는 총은 받는다
 */
SW_TEST_CASE( WeaponTest, StateRoundTripKeepsTheNextShot )
{
    WeaponState original;
    SW_REQUIRE_TRUE( original.equip( WeaponTestUtil::makeRifle(), WeaponTestUtil::makeRound(), 7, WorldSeed::makeFixed( 1234u ) ) );
    const Ray         aim;
    WeaponState::Shot shot;
    SW_REQUIRE_TRUE( original.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    original.update( GameSeconds{ 0.1f } );

    Archive written;
    original.writeState( written );
    const int32 writtenMagazine = original.getMagazineAmmo(); // 아래에서 원본이 한 발 더 쏘므로 쓴 때의 탄창을 잡아 둔다
    WeaponState restored;
    SW_REQUIRE_TRUE( restored.equip( WeaponTestUtil::makeRifle(), WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( original.getMagazineAmmo(), restored.getMagazineAmmo() );
    SW_EXPECT_EQUAL( original.getReserveAmmo(), restored.getReserveAmmo() );

    WeaponState::Shot originalShot;
    WeaponState::Shot restoredShot;
    SW_REQUIRE_TRUE( original.pullTrigger( aim, true, originalShot ) == WeaponFireResult::Fired );
    SW_REQUIRE_TRUE( restored.pullTrigger( aim, true, restoredShot ) == WeaponFireResult::Fired );
    SW_EXPECT_TRUE( originalShot._listRay[0]._direction == restoredShot._listRay[0]._direction );

    WeaponDef other = WeaponTestUtil::makeRifle();
    other._id       = hashed_string( "pistol" );
    WeaponState wrong;
    SW_REQUIRE_TRUE( wrong.equip( other, WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );
    Archive again( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( wrong.readState( again ) );

    ProjectileDef slug = WeaponTestUtil::makeRound();
    slug._id           = hashed_string( "slug" );
    WeaponState otherRound;
    SW_REQUIRE_TRUE( otherRound.equip( WeaponTestUtil::makeRifle(), slug, 0, WorldSeed::makeFixed( 1u ) ) );
    Archive slugReading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( otherRound.readState( slugReading ) ); // 다른 탄을 장전한 총은 그 상태를 받지 않는다

    // 정의가 없는 총(오브젝트 스냅숏으로 되살린 주인)은 상태를 받고, 정의는 읽은 뒤에 묶는다
    WeaponState unbound;
    Archive     unboundReading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( unbound.readState( unboundReading ) );
    SW_EXPECT_EQUAL( writtenMagazine, unbound.getMagazineAmmo() );
    SW_REQUIRE_TRUE( unbound.replaceDefinition( WeaponTestUtil::makeRifle(), WeaponTestUtil::makeRound() ) );
    SW_EXPECT_EQUAL( writtenMagazine, unbound.getMagazineAmmo() );
}

/** @brief [WeaponTest] 정의를 다시 묶어도(무기 표 다시 읽기) 탄창 · 예비탄은 그대로고, 탄창이 작아졌을 때만 넘는 탄이 예비탄으로 간다 */
SW_TEST_CASE( WeaponTest, ReplacedDefinitionKeepsAmmoWithinTheNewMagazine )
{
    WeaponDef   weapon = WeaponTestUtil::makeRifle();
    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( weapon, WeaponTestUtil::makeRound(), 4, WorldSeed::makeFixed( 1u ) ) ); // 넘는 탄 둘이 예비탄 상한(7) 안에 들어갈 자리를 남긴다
    const int32 total = state.getMagazineAmmo() + state.getReserveAmmo();

    weapon._magazineSize = 8;
    SW_REQUIRE_TRUE( state.replaceDefinition( weapon, WeaponTestUtil::makeRound() ) );
    SW_EXPECT_EQUAL( 5, state.getMagazineAmmo() );
    SW_EXPECT_EQUAL( 4, state.getReserveAmmo() );

    weapon._magazineSize = 3;
    SW_REQUIRE_TRUE( state.replaceDefinition( weapon, WeaponTestUtil::makeRound() ) );
    SW_EXPECT_EQUAL( 3, state.getMagazineAmmo() );
    SW_EXPECT_EQUAL( total, state.getMagazineAmmo() + state.getReserveAmmo() );
}

/** @brief [WeaponTest] 발사 · 재장전 시작 · 빈 방아쇠의 소리는 무기 표의 것이 한 번씩 나고, 빈 방아쇠는 새로 당길 때만 나며, 적지 않은 소리는 나지 않는다 */
SW_TEST_CASE( WeaponTest, SoundsComeFromTheWeaponTable )
{
    RecordingSoundPlayer player;
    SubsystemCollection  scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<ISoundPlayer>( &player ) );
    game::ScopedGameScope scopedScope( scope );
    WeaponDef             weapon = WeaponTestUtil::makeRifle();
    weapon._magazineSize         = 1;
    weapon._fireSound            = hashed_string( "Fire" );
    weapon._reloadSound          = hashed_string( "Reload" );
    weapon._emptySound           = hashed_string( "Empty" );
    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( weapon, WeaponTestUtil::makeRound(), 1, WorldSeed::makeFixed( 1u ) ) );
    const Ray         aim;
    WeaponState::Shot shot;
    GameSoundQueue    queue;
    state.queueSound( queue );
    SW_EXPECT_TRUE( queue.isEmpty() );

    SW_EXPECT_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    state.queueSound( queue, float3{ 3.0f, 0.0f, 0.0f } );
    state.queueSound( queue ); // 같은 일은 한 번만
    queue.playAll();
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( player.getPosted().size() ) );
    SW_EXPECT_TRUE( player.getPosted()[0] == hashed_string( "Fire" ) );
    SW_EXPECT_EQUAL( 3.0f, player.getLastX() );

    state.update( GameSeconds{ 1.0f } );
    SW_EXPECT_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::EmptyMagazine );
    state.update( GameSeconds{ 2.0f } ); // 예비탄 하나를 넣었다
    SW_EXPECT_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    state.update( GameSeconds{ 1.0f } );
    SW_EXPECT_TRUE( state.pullTrigger( aim, false, shot ) == WeaponFireResult::OutOfAmmo ); // 누르고 있는 빈 총은 조용하다
    state.queueSound( queue );
    queue.playAll();
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( player.getPosted().size() ) );
    SW_EXPECT_TRUE( player.getPosted()[1] == hashed_string( "Fire" ) );
    SW_EXPECT_TRUE( player.getPosted()[2] == hashed_string( "Reload" ) );
    SW_EXPECT_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::OutOfAmmo );
    state.queueSound( queue );
    queue.playAll();
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( player.getPosted().size() ) );
    SW_EXPECT_TRUE( player.getPosted()[3] == hashed_string( "Empty" ) );

    WeaponState silent;
    SW_REQUIRE_TRUE( silent.equip( WeaponTestUtil::makeRifle(), WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );
    SW_EXPECT_TRUE( silent.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    silent.queueSound( queue );
    SW_EXPECT_TRUE( queue.isEmpty() );
}

/** @brief [WeaponTest] 때맞춘 장전은 성공 구간에서 바로 끝나고, 구간 밖에서 누르면 한 번만 걸려 그만큼 늦게 끝난다. 약실 총은 탄이 남은 채 갈면 한 발이 더 남는다 */
SW_TEST_CASE( WeaponTest, ActiveReloadAndChamber )
{
    WeaponDef weapon          = WeaponTestUtil::makeRifle();
    weapon._activeReloadBegin = 0.4f;
    weapon._activeReloadEnd   = 0.6f;
    weapon._bChambered        = SW_TRUE;
    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( weapon, WeaponTestUtil::makeRound(), 7, WorldSeed::makeFixed( 1u ) ) );
    const Ray         aim;
    WeaponState::Shot shot;
    SW_REQUIRE_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    SW_REQUIRE_TRUE( state.pressReload() == WeaponReloadResult::Started );
    state.update( GameSeconds{ 0.5f } );
    SW_EXPECT_TRUE( state.pressReload() == WeaponReloadResult::Perfect );
    SW_EXPECT_EQUAL( 6, state.getMagazineAmmo() );
    SW_EXPECT_EQUAL( 5, state.getReserveAmmo() );

    SW_REQUIRE_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    SW_REQUIRE_TRUE( state.pressReload() == WeaponReloadResult::Started );
    SW_EXPECT_TRUE( state.pressReload() == WeaponReloadResult::Jammed );
    SW_EXPECT_TRUE( state.pressReload() == WeaponReloadResult::Ignored );
    state.update( GameSeconds{ 1.5f } );
    SW_EXPECT_TRUE( state.isReloading() );
    state.update( GameSeconds{ 0.6f } );
    SW_EXPECT_FALSE( state.isReloading() );
    SW_EXPECT_EQUAL( 6, state.getMagazineAmmo() );
}

/** @brief [WeaponTest] 반동 패턴은 연사 차례대로 가고 마지막 줄에 머물며, 쉬면 처음으로 돌아간다. 열이 차면 식을 때까지 쏘지 못한다 */
SW_TEST_CASE( WeaponTest, RecoilPatternAndOverheat )
{
    WeaponDef        weapon = WeaponTestUtil::makeRifle();
    WeaponRecoilStep first;
    first._pitch = Radians::fromRadians( 0.1f );
    WeaponRecoilStep second;
    second._pitch       = Radians::fromRadians( 0.2f );
    weapon._listRecoil  = { first, second };
    weapon._heatPerShot = 0.3f;
    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( weapon, WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );
    const Ray         aim;
    WeaponState::Shot shot;
    const float32     arrPitch[] = { 0.1f, 0.2f, 0.2f };
    for ( const float32 pitch : arrPitch )
    {
        SW_REQUIRE_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
        SW_EXPECT_EQUAL( pitch, shot._recoilPitch.radians() );
        state.update( GameSeconds{ 0.1f } );
    }
    state.update( GameSeconds{ 1.0f } ); // 열도 함께 식는다
    SW_REQUIRE_TRUE( state.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    SW_EXPECT_EQUAL( 0.1f, shot._recoilPitch.radians() );

    weapon._heatPerShot = 0.6f;
    WeaponState hot;
    SW_REQUIRE_TRUE( hot.equip( weapon, WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );
    SW_REQUIRE_TRUE( hot.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    hot.update( GameSeconds{ 0.1f } );
    SW_REQUIRE_TRUE( hot.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
    hot.update( GameSeconds{ 0.1f } );
    SW_EXPECT_TRUE( hot.pullTrigger( aim, true, shot ) == WeaponFireResult::Overheated );
    hot.update( GameSeconds{ 2.0f } );
    SW_EXPECT_TRUE( hot.pullTrigger( aim, true, shot ) == WeaponFireResult::Fired );
}

/** @brief [WeaponTest] 같은 자리의 부착물은 갈아 끼우고, 탄창이 줄면 넘는 탄은 예비탄으로 간다. 영점은 한 칸씩 돌고, 유효 구간 탄은 그 거리에서 더 세다 */
SW_TEST_CASE( WeaponTest, AttachmentZeroAndSweetSpot )
{
    WeaponDef weapon = WeaponTestUtil::makeRifle();
    weapon._zeroStep = 100.0f;
    weapon._zeroMax  = 300.0f;
    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( weapon, WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );

    WeaponAttachmentDef extended;
    extended._id            = hashed_string( "extended" );
    extended._slot          = hashed_string( "Magazine" );
    extended._magazineBonus = 3;
    SW_REQUIRE_TRUE( state.attach( extended ) );
    SW_EXPECT_EQUAL( 8, state.getDef()._magazineSize );
    WeaponAttachmentDef small = extended;
    small._id                 = hashed_string( "small" );
    small._magazineBonus      = -2;
    SW_REQUIRE_TRUE( state.attach( small ) );
    SW_EXPECT_EQUAL( 3, state.getMagazineAmmo() );
    SW_EXPECT_EQUAL( 2, state.getReserveAmmo() );
    SW_EXPECT_EQUAL( size_t( 1 ), state.getAttachmentIDs().size() );

    SW_EXPECT_EQUAL( 100.0f, state.getZeroDistance() );
    SW_EXPECT_TRUE( state.cycleZero() );
    SW_EXPECT_TRUE( state.cycleZero() );
    SW_EXPECT_EQUAL( 300.0f, state.getZeroDistance() );
    SW_EXPECT_TRUE( state.cycleZero() );
    SW_EXPECT_EQUAL( 100.0f, state.getZeroDistance() );

    ProjectileDef marksman      = WeaponTestUtil::makeRound();
    marksman._sweetStart        = 40.0f;
    marksman._sweetEnd          = 60.0f;
    marksman._sweetScale        = 2.0f;
    const ResolvedShot resolved = ResolvedShot::resolve( marksman, {}, {} );
    SW_EXPECT_EQUAL( 20.0f, resolved.computeDamage( 50.0f, false ) );
    SW_EXPECT_EQUAL( 10.0f, resolved.computeDamage( 100.0f, false ) );
}

/** @brief [WeaponTest] 정조준은 `_adsTime` 에 걸쳐 들어가고, 숨은 다 쓰면 절반이 찰 때까지 다시 참지 못한다 */
SW_TEST_CASE( WeaponTest, HandlingAimAndBreath )
{
    WeaponDef weapon       = WeaponTestUtil::makeRifle();
    weapon._adsTime        = sw::Duration::fromSeconds( 1 );
    weapon._adsSpreadScale = 0.5f;
    weapon._swayAngle      = Radians::fromRadians( 0.01f );
    WeaponHandling        handling;
    WeaponHandling::Input input;
    input._bAim = true;
    handling.update( GameSeconds{ 0.5f }, weapon, input );
    SW_EXPECT_EQUAL( 0.5f, handling.getAimBlend() );
    SW_EXPECT_EQUAL( 0.75f, handling.getSpreadScale( weapon ) );

    input._bHoldBreath = true;
    for ( int32 stepIndex = 0; stepIndex < 8; ++stepIndex )
    {
        handling.update( GameSeconds{ 0.5f }, weapon, input );
    }
    SW_EXPECT_EQUAL( 0.0f, handling.getBreath() );
    SW_EXPECT_TRUE( handling.isExhausted() );
    handling.update( GameSeconds{ 1.0f }, weapon, input );
    SW_EXPECT_TRUE( handling.isExhausted() );
    handling.update( GameSeconds{ 2.0f }, weapon, input );
    SW_EXPECT_FALSE( handling.isExhausted() );
}

/**
 * @brief [WeaponTest] 거치는 흔들림을 줄이고, 걸은 뒤에는 심박이 남아 흔들림이 크며, 기울기는 0.2 초에 다 기울고 놓으면 돌아온다
 */
SW_TEST_CASE( WeaponTest, RestedSwayHeartRateAndLean )
{
    WeaponDef weapon        = WeaponTestUtil::makeRifle();
    weapon._swayAngle       = Radians::fromRadians( 0.01f );
    weapon._restedSwayScale = 0.5f;

    WeaponHandling        standing;
    WeaponHandling        rested;
    WeaponHandling::Input input;
    input._bAim = true;
    standing.update( GameSeconds{ 1.0f }, weapon, input );
    input._bRested = true;
    rested.update( GameSeconds{ 1.0f }, weapon, input );
    SW_EXPECT_TRUE( rested.isRested() );
    SW_EXPECT_FALSE( standing.isRested() );
    SW_EXPECT_EQUAL( standing.computeSway( weapon )._x * 0.5f, rested.computeSway( weapon )._x );

    input._bRested = false;
    input._bMoving = true;
    standing.update( GameSeconds{ 1.0f }, weapon, input );
    SW_EXPECT_EQUAL( 85.0f, standing.getHeartRate() ); // 초당 25 씩 오른다
    input._bMoving = false;
    standing.update( GameSeconds{ 1.0f }, weapon, input );
    SW_EXPECT_EQUAL( 75.0f, standing.getHeartRate() ); // 내려올 때는 초당 10

    input._bLeanRight = true;
    standing.update( GameSeconds{ 0.1f }, weapon, input );
    SW_EXPECT_EQUAL( 0.5f, standing.getLeanBlend() );
    standing.update( GameSeconds{ 0.5f }, weapon, input );
    SW_EXPECT_EQUAL( 1.0f, standing.getLeanBlend() );
    input._bLeanRight = false;
    standing.update( GameSeconds{ 0.5f }, weapon, input );
    SW_EXPECT_EQUAL( 0.0f, standing.getLeanBlend() );
}

/**
 * @brief [WeaponTest] 부착물이 총성 반경과 거치 배율을 곱한다(소음기 · 양각대)
 */
SW_TEST_CASE( WeaponTest, AttachmentScalesNoiseAndRest )
{
    WeaponDef weapon          = WeaponTestUtil::makeRifle();
    weapon._noiseRadius       = 40.0f;
    weapon._restedRecoilScale = 0.8f;
    WeaponState state;
    SW_REQUIRE_TRUE( state.equip( weapon, WeaponTestUtil::makeRound(), 0, WorldSeed::makeFixed( 1u ) ) );

    WeaponAttachmentDef suppressor;
    suppressor._id         = hashed_string( "suppressor" );
    suppressor._slot       = hashed_string( "Muzzle" );
    suppressor._noiseScale = 0.25f;
    SW_REQUIRE_TRUE( suppressor.compileFits( "test" ) );
    WeaponAttachmentDef bipod;
    bipod._id                = hashed_string( "bipod" );
    bipod._slot              = hashed_string( "Grip" );
    bipod._restedRecoilScale = 0.5f;
    SW_REQUIRE_TRUE( bipod.compileFits( "test" ) );

    SW_REQUIRE_TRUE( state.attach( suppressor ) );
    SW_REQUIRE_TRUE( state.attach( bipod ) );
    SW_EXPECT_EQUAL( 10.0f, state.getDef()._noiseRadius );
    SW_EXPECT_EQUAL( 0.4f, state.getDef()._restedRecoilScale );
}

/**
 * @brief [WeaponTest] 제압은 탄이 지난 선분에서 잰다 — 반경 안을 스치면 참, 총구 뒤 · 반경 밖 · 반경 0 은 거짓
 */
SW_TEST_CASE( WeaponTest, SuppressionMeasuresTheFlownSegment )
{
    WeaponDef weapon       = WeaponTestUtil::makeRifle();
    weapon._suppressRadius = 1.0f;
    const float3 from{ 0.0f, 0.0f, 0.0f };
    const float3 to{ 0.0f, 0.0f, 10.0f };
    SW_EXPECT_TRUE( weapon.isSuppressing( from, to, float3{ 0.5f, 0.0f, 5.0f } ) );
    SW_EXPECT_FALSE( weapon.isSuppressing( from, to, float3{ 1.5f, 0.0f, 5.0f } ) );
    SW_EXPECT_FALSE( weapon.isSuppressing( from, to, float3{ 0.0f, 0.0f, -2.0f } ) );
    weapon._suppressRadius = 0.0f;
    SW_EXPECT_FALSE( weapon.isSuppressing( from, to, float3{ 0.0f, 0.0f, 5.0f } ) );
}

SW_TEST_CASE( WeaponTest, SoundQueueTakesNamesInOrder )
{
    RecordingSoundPlayer player;
    SubsystemCollection  scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<ISoundPlayer>( &player ) );
    game::ScopedGameScope scopedScope( scope );
    GameSoundQueue        queue;
    const hashed_string   step( "Step" ); // 게임 코드는 데이터 칸을 넘긴다 — 테스트는 그 칸 값을 직접 만든다
    queue.queueEvent( step );
    queue.queueEvent( hashed_string( "step" ), float3{ 2.0f, 0.0f, 0.0f } ); // 이름은 대소문자를 무시한다
    SW_EXPECT_FALSE( queue.isEmpty() );
    queue.clear();
    SW_EXPECT_TRUE( queue.isEmpty() );
    queue.queueEvent( step );
    queue.queueEvent( hashed_string( "Jump" ), float3{ 2.0f, 0.0f, 0.0f } );
    queue.playAll();
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( player.getPosted().size() ) );
    SW_EXPECT_TRUE( player.getPosted()[0] == hashed_string( "STEP" ) );
    SW_EXPECT_TRUE( player.getPosted()[1] == hashed_string( "Jump" ) );
    SW_EXPECT_EQUAL( 2.0f, player.getLastX() );
    SW_EXPECT_TRUE( queue.isEmpty() );
}

/** @brief [WeaponTest] 무기 표의 `<TriggerEffect>` 줄은 방아쇠마다 효과가 되고, 줄이 없는 방아쇠와 줄이 없는 무기는 꺼진 효과다 */
SW_TEST_CASE( WeaponTest, TriggerEffectRowsReadPerTrigger )
{
    WeaponCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"xml(<WeaponCatalog>
  <Weapon id="shotgun" projectile="shell">
    <TriggerEffect trigger="Right" mode="Weapon" start="0.2" end="0.5" strength="1"/>
    <TriggerEffect trigger="Left" mode="Feedback" start="0.25" strength="0.5"/>
  </Weapon>
  <Weapon id="rifle" projectile="round">
    <TriggerEffect trigger="Right" mode="Vibration" start="0.3" strength="0.5" frequency="10"/>
  </Weapon>
  <Weapon id="plain" projectile="round"/>
</WeaponCatalog>)xml",
                                                   "WeaponTest" ) );
    const WeaponDef* const pShotgun = catalog.find( hashed_string( "shotgun" ) );
    const WeaponDef* const pRifle   = catalog.find( hashed_string( "rifle" ) );
    const WeaponDef* const pPlain   = catalog.find( hashed_string( "plain" ) );
    SW_REQUIRE_TRUE( pShotgun != nullptr && pRifle != nullptr && pPlain != nullptr );

    const GamepadTriggerEffect pull = pShotgun->getTriggerEffect( GamepadTrigger::Right );
    SW_EXPECT_TRUE( pull._mode == GamepadTriggerEffectMode::Weapon );
    SW_EXPECT_NEAR( 0.2f, pull._start, 0.0001f );
    SW_EXPECT_EQUAL( 0.5f, pull._end );
    SW_EXPECT_EQUAL( 1.0f, pull._strength );
    const GamepadTriggerEffect aim = pShotgun->getTriggerEffect( GamepadTrigger::Left );
    SW_EXPECT_TRUE( aim._mode == GamepadTriggerEffectMode::Feedback );
    SW_EXPECT_EQUAL( 0.25f, aim._start );
    SW_EXPECT_EQUAL( 0.5f, aim._strength );

    const GamepadTriggerEffect shake = pRifle->getTriggerEffect( GamepadTrigger::Right );
    SW_EXPECT_TRUE( shake._mode == GamepadTriggerEffectMode::Vibration );
    SW_EXPECT_EQUAL( 10.0f, shake._frequency );
    SW_EXPECT_TRUE( pRifle->getTriggerEffect( GamepadTrigger::Left ) == GamepadTriggerEffect{} );  // 줄이 없는 방아쇠
    SW_EXPECT_TRUE( pPlain->getTriggerEffect( GamepadTrigger::Right ) == GamepadTriggerEffect{} ); // 줄이 없는 무기
}

/** @brief [WeaponTest] 한 방아쇠에 `<TriggerEffect>` 줄이 둘이면 어느 쪽이 걸릴지 줄 차례에 달리므로 오류를 남기고 파일째 거절한다 */
SW_TEST_CASE( WeaponTest, TriggerEffectRowsRefuseRepeats )
{
    SW_EXPECT_LOG( "Weapon.TriggerEffectRepeated" );
    SW_EXPECT_LOG( "Weapon.WeaponInvalidFieldsSkipped" );
    WeaponCatalog repeated;
    SW_EXPECT_FALSE( repeated.loadFromDetachedText( R"xml(<WeaponCatalog>
  <Weapon id="twice" projectile="round">
    <TriggerEffect trigger="Right" mode="Weapon" strength="1"/>
    <TriggerEffect trigger="Right" mode="Feedback" strength="0.5"/>
  </Weapon>
</WeaponCatalog>)xml",
                                                    "WeaponTest" ) );
}

/** @brief [WeaponTest] 방아쇠에 아무 힘도 내지 않는 `<TriggerEffect>` 값(끝이 시작 이하인 걸림, 진동수 없는 떨림, 방식 없음)은 오류를 남기고 파일째 거절한다 */
SW_TEST_CASE( WeaponTest, TriggerEffectRowsRefuseEmptyEffects )
{
    SW_EXPECT_LOG( "Weapon.WeaponInvalidFieldsSkipped" );
    const auto isLoaded = []( const string& row )
    {
        WeaponCatalog catalog;
        string        text = "<WeaponCatalog><Weapon id=\"one\" projectile=\"round\">";
        text += row;
        text += "</Weapon></WeaponCatalog>";
        return catalog.loadFromDetachedText( text, "WeaponTest" );
    };
    SW_EXPECT_LOG( "Weapon.TriggerEffectInvalid" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( isLoaded( R"xml(<TriggerEffect trigger="Right" mode="Weapon" start="0.5" end="0.5" strength="1"/>)xml" ) );
    SW_EXPECT_FALSE( isLoaded( R"xml(<TriggerEffect trigger="Right" mode="Vibration" strength="1"/>)xml" ) );
    SW_EXPECT_FALSE( isLoaded( R"xml(<TriggerEffect trigger="Right" strength="1"/>)xml" ) );
    SW_EXPECT_TRUE( isLoaded( R"xml(<TriggerEffect trigger="Right" mode="Off"/>)xml" ) ); // 물려받은 효과를 끄는 줄이다
}

SW_TEST_FILE_END()
