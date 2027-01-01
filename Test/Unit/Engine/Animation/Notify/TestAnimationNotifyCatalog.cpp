// AnimationNotifyTableTest — 알림 테이블(`*.notifies.xml`)의 `<FootContact>` 줄 읽기(칸은 AnimationFootContactDef 의 PROPERTY).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Animation/Notify/AnimationNotifyCatalog.h"
#include "Engine/World/Character/Socket/SocketSet.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestAnimationNotifyCatalog )

using namespace sw;

/**
 * @brief [AnimationNotifyTableTest] 발 닿음 — 밑줄 이름 칸(`contact_height` 등)을 읽고, 읽은 값을 그대로 둔다
 */
SW_TEST_CASE( AnimationNotifyTableTest, FootContactReadsUnderscoreProperties )
{
    AnimationNotifyCatalog table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"(<AnimationNotifies>
        <Notify name="FootL" handler="Footstep" socket="foot_l"/>
        <FootContact notify="FootL" bone="foot.l" contact_height="0.05" release_height="0.12" max_vertical_speed="0.6"/>
    </AnimationNotifies>)",
                                                 "good" ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( table.getFootContacts().size() ) );
    const AnimationFootContactDef& def = table.getFootContacts()[0];
    SW_EXPECT_TRUE( def._bone == hashed_string( "foot.l" ) );
    SW_EXPECT_NEAR( 0.05f, def._contactHeight, 1e-6f );
    SW_EXPECT_NEAR( 0.12f, def._releaseHeight, 1e-6f );
    SW_EXPECT_NEAR( 0.6f, def._maxVerticalSpeed, 1e-6f );
}

namespace
{
    /** @brief 표에 `<FootContact>` 한 줄을 붙여 읽습니다(알림 `FootL` 은 늘 있다). */
    bool loadFootContactLine( const utf8* pLine )
    {
        AnimationNotifyCatalog                   table;
        StringBuilder<constant::buffer::kMax256> xml;
        xml.appendFormat( R"(<AnimationNotifies><Notify name="FootL" handler="Footstep" socket="foot_l"/>%#</AnimationNotifies>)", pLine );
        return table.loadFromDetachedText( xml.view(), "bad" );
    }
} // namespace

/** @brief [AnimationNotifyTableTest] 발 닿음 — 필수 칸이 빠지면 읽기 오류다. 적지 않은 칸의 초기값(0)은 범위 오류를 덧붙이지 않는다 */
SW_TEST_CASE( AnimationNotifyTableTest, FootContactRejectsMissingField )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( loadFootContactLine( R"(<FootContact notify="FootL" bone="foot.l" contact_height="0.05" release_height="0.12"/>)" ) );
}

/** @brief [AnimationNotifyTableTest] 발 닿음 — 세로 속도 0 은 PROPERTY( Min ) 밖이다 */
SW_TEST_CASE( AnimationNotifyTableTest, FootContactRejectsZeroSpeed )
{
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" ); // XML 칸 읽기는 형식 공통 id 로도 적는다
    SW_EXPECT_FALSE( loadFootContactLine( R"(<FootContact notify="FootL" bone="foot.l" contact_height="0.05" release_height="0.12" max_vertical_speed="0"/>)" ) );
}

/** @brief [AnimationNotifyTableTest] 발 닿음 — 놓는 높이가 닿는 높이 위여야 한다 */
SW_TEST_CASE( AnimationNotifyTableTest, FootContactRejectsHeightOrder )
{
    SW_EXPECT_LOG( "Character.FootContactHeightOrder" );
    SW_EXPECT_FALSE( loadFootContactLine( R"(<FootContact notify="FootL" bone="foot.l" contact_height="0.2" release_height="0.12" max_vertical_speed="0.6"/>)" ) );
}

/** @brief [AnimationNotifyTableTest] 표는 스폰 알림의 프리팹만 함께 읽을 에셋으로 낸다(처리기 이름은 대소문자를 가리지 않는다) — 빠지면 첫 알림의 프레임이 프리팹을 동기로 읽는다 */
SW_TEST_CASE( AnimationNotifyTableTest, ListsSpawnedPrefabs )
{
    AnimationNotifyCatalog table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"(<AnimationNotifies>
        <Notify name="FootL" handler="Footstep" socket="foot_l"/>
        <Notify name="Release" handler="spawnprefab" prefab="engine/prefabs/notify_arrow.prefab.xml" socket="hand_r"/>
    </AnimationNotifies>)",
                                                 "spawn" ) );
    vector<string> listPath;
    table.collectReferencedAssetPaths( listPath );
    SW_EXPECT_TRUE( ( listPath == vector<string>{ "engine/prefabs/notify_arrow.prefab.xml" } ) );
}

/**
 * @brief [AnimationNotifyTableTest] 차이 파일 — 알림은 이름, 발 닿음은 알림 이름이 열쇠다. 처리기가 바뀌면 인자가 달라지므로 `_op="Replace"` 다
 */
SW_TEST_CASE( AnimationNotifyTableTest, ChildTableMergesByKeys )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.notifies.xml" ), R"(<AnimationNotifies>
        <Notify name="FootL" handler="Footstep" socket="foot_l"/>
        <Notify name="FootR" handler="Footstep" socket="foot_r"/>
        <FootContact notify="FootL" bone="foot.l" contact_height="0.05" release_height="0.12" max_vertical_speed="0.6"/>
    </AnimationNotifies>)" )
                         .has_value() );
    const string                             baseID = test::ScopedScratchDomain::makeID( "base.notifies.xml" ).str();
    AnimationNotifyCatalog                   table;
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<AnimationNotifies _base=\"%#\"><Notify name=\"FootR\" _op=\"Remove\"/><FootContact notify=\"FootL\" bone=\"foot.b\"/></AnimationNotifies>", baseID );
    SW_REQUIRE_TRUE( table.loadFromDetachedText( xml.view(), "child" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, table.getEntries().size() );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( table.getFootContacts().size() ) );
    SW_EXPECT_TRUE( table.getFootContacts()[0]._bone == hashed_string( "foot.b" ) );
    SW_EXPECT_NEAR( 0.05f, table.getFootContacts()[0]._contactHeight, 1e-6f ); // 물려받음
}

/**
 * @brief [AnimationNotifyTableTest] 소켓 세트 차이 파일 — 소켓과 가상 뼈는 이름이 열쇠이고, 적지 않은 칸은 물려받는다
 */
SW_TEST_CASE( AnimationNotifyTableTest, ChildSocketSetMergesByName )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.sockets.xml" ), R"(<SocketSet>
        <Socket name="Eyes" parent="head" translation="0 1 0" type="Attach"/>
        <Socket name="Chest" parent="spine" type="Attach"/>
    </SocketSet>)" )
                         .has_value() );
    const string    baseID = test::ScopedScratchDomain::makeID( "base.sockets.xml" ).str();
    SocketTypeTable types;
    types.addType( hashed_string( "Attach" ) );
    SocketSet                                sockets;
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<SocketSet _base=\"%#\"><Socket name=\"Eyes\" parent=\"head_b\"/><Socket name=\"Chest\" _op=\"Remove\"/></SocketSet>", baseID );
    SW_REQUIRE_TRUE( sockets.loadFromDetachedText( xml.view(), "child", types ) );
    const SocketDef* pEyes = sockets.findSocket( hashed_string( "Eyes" ) );
    SW_REQUIRE_TRUE( pEyes != nullptr );
    SW_EXPECT_TRUE( pEyes->_parent == hashed_string( "head_b" ) );
    SW_EXPECT_NEAR( 1.0f, pEyes->_translation._y, 1e-6f ); // 물려받음
    SW_EXPECT_TRUE( sockets.findSocket( hashed_string( "Chest" ) ) == nullptr );
}

/**
 * @brief [AnimationNotifyTableTest] 소켓 세트 변형 저장 — 부모(`_base`)를 가리키던 세트는 부모와의 차이로 쓴다(물려받은 칸 · 지운 소켓). 저장 → 다시 읽기가 같은 세트다
 */
SW_TEST_CASE( AnimationNotifyTableTest, ChildSocketSetSavesOnlyItsDifference )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.sockets.xml" ), R"(<SocketSet>
        <Socket name="Eyes" parent="head" translation="0 1 0" type="Attach"/>
        <Socket name="Chest" parent="spine" type="Attach"/>
    </SocketSet>)" )
                         .has_value() );
    const string    baseID = test::ScopedScratchDomain::makeID( "base.sockets.xml" ).str();
    SocketTypeTable types;
    types.addType( hashed_string( "Attach" ) );
    SocketSet                                sockets;
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<SocketSet _base=\"%#\"><Socket name=\"Eyes\" parent=\"head_b\"/><Socket name=\"Chest\" _op=\"Remove\"/></SocketSet>", baseID );
    SW_REQUIRE_TRUE( sockets.loadFromDetachedText( xml.view(), "child", types ) );
    SocketDef eyes    = *sockets.findSocket( hashed_string( "Eyes" ) );
    eyes._translation = float3{ 0.0f, 2.0f, 0.0f };
    sockets.addSocket( eyes );

    const optional<AbsolutePath> childPath = AbsolutePath::tryMake( domain.makeDiskPath( "child.sockets.xml" ).str() );
    SW_REQUIRE_TRUE( childPath.has_value() );
    SW_REQUIRE_TRUE( sockets.saveToFile( *childPath, types ) );
    string saved;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( *childPath, saved ).has_value() );
    SW_EXPECT_TRUE( saved.find( baseID ) != string::npos );
    SW_EXPECT_TRUE( saved.find( "Remove" ) != string::npos ); // 부모의 Chest 를 지운 것도 차이다
    SW_EXPECT_TRUE( saved.find( "Attach" ) == string::npos ); // 물려받은 종류는 적지 않는다

    SocketSet reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromAsset( test::ScopedScratchDomain::makeID( "child.sockets.xml" ), types ) );
    const SocketDef* pEyes = reloaded.findSocket( hashed_string( "Eyes" ) );
    SW_REQUIRE_TRUE( pEyes != nullptr );
    SW_EXPECT_TRUE( pEyes->_parent == hashed_string( "head_b" ) );
    SW_EXPECT_TRUE( pEyes->_type == hashed_string( "Attach" ) );
    SW_EXPECT_NEAR( 2.0f, pEyes->_translation._y, 1e-6f );
    SW_EXPECT_TRUE( reloaded.findSocket( hashed_string( "Chest" ) ) == nullptr );
    SW_EXPECT_EQUAL( sockets.saveToString(), reloaded.saveToString() );
    SW_REQUIRE_TRUE( reloaded.saveToFile( *childPath, types ) ); // 다시 읽은 세트도 부모를 기억해 같은 차이를 쓴다
    string savedAgain;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( *childPath, savedAgain ).has_value() );
    SW_EXPECT_EQUAL( saved, savedAgain );
}

/** @brief [AnimationNotifyTableTest] 소켓으로 맞히는 처리기는 HitWindow 뿐이다 — 그 표를 단 유닛은 화면 밖에서도 본을 갱신해야 한다(`SkeletalMeshComponent::validateBonesWhenNotRendered`). 발소리 · 카메라 흔들림 · 이벤트는 요구하지 않는다(이벤트 맞힘은 시간 단계 알림이다) */
SW_TEST_CASE( AnimationNotifyTableTest, OnlyHitWindowUsesBonesForHitDetection )
{
    const sw::IAnimationNotifyHandler* pHitWindow = sw::AnimationNotifyHandlerRegistry::find( "HitWindow" );
    SW_REQUIRE_NOT_NULL( pHitWindow );
    SW_EXPECT_TRUE( pHitWindow->needsBonesWhenNotRendered() );
    for ( const utf8* pName : { "PlaySound", "SpawnPrefab", "Footstep", "CameraShake", "AbilityEvent", "MotionWarp", "Cue", "GameAction" } )
    {
        const sw::IAnimationNotifyHandler* pHandler = sw::AnimationNotifyHandlerRegistry::find( pName );
        SW_REQUIRE_NOT_NULL( pHandler );
        SW_EXPECT_FALSE( pHandler->needsBonesWhenNotRendered() );
    }
}

/** @brief [AnimationNotifyTableTest] 처리기(엔진 · 게임 층)의 이름 목록이 그대로다. 등록 줄이 빠지거나 이름이 바뀌면 그 처리기를 쓰는 표가 통째로 읽히지 않는다 */
SW_TEST_CASE( AnimationNotifyTableTest, EngineHandlerNamesStayTheSame )
{
    SW_EXPECT_EQUAL( string( "AbilityEvent, CameraShake, Cue, Footstep, GameAction, HitWindow, MotionWarp, PlaySound, SpawnPrefab" ), AnimationNotifyHandlerRegistry::joinNames() );
}

/** @brief [AnimationNotifyTableTest] 틀린 `when` · 선언 안 된 태그 · 모르는 동작은 첫 알림이 아니라 표 읽기에서 진다 */
SW_TEST_CASE( AnimationNotifyTableTest, RejectsBadWhenTagsAndAction )
{
    AnimationNotifyCatalog table;
    SW_EXPECT_LOG( "Character.NotifyConditionInvalid" );
    SW_EXPECT_FALSE( table.loadFromDetachedText( R"xml(<AnimationNotifies><Notify name="A" handler="CameraShake" when="noSuchCondition()"/></AnimationNotifies>)xml", "bad when" ) );
    SW_EXPECT_LOG( "DeclaredNameRegistry.Undeclared" );
    SW_EXPECT_LOG( "Character.NotifyValueUnreadable" );
    SW_EXPECT_FALSE( table.loadFromDetachedText( R"(<AnimationNotifies><Notify name="A" handler="Footstep" socket="foot_l" tags="AnimationNotifyTableTest.Undeclared"/></AnimationNotifies>)", "bad tags" ) );
    SW_EXPECT_LOG( "GameAction.Invalid" );
    SW_EXPECT_FALSE( table.loadFromDetachedText( R"(<AnimationNotifies><Notify name="A" handler="GameAction" action="noSuch.action"/></AnimationNotifies>)", "bad action" ) );
}

SW_TEST_FILE_END()
