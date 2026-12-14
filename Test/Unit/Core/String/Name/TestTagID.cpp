// TagIDTest: 태그 등록 표 규칙. 선언된 이름만 태그가 되고(대소문자 무시), 부모 판정은 표의 부모 링크로 한다. 표 파일 읽기는 TagTableTest 가 본다.
// 이름 풀(hashed_string) 자체의 규칙은 StringTest.HashedStringFollowsFNameRules 가 본다.
#include "pch.h"

#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

SW_TEST_FILE_BEGIN( TestTagID )

using namespace sw;

/** @brief [TagIDTest] 선언된 이름은 대소문자와 상관없이 같은 태그이고, 선언되지 않은 이름은 태그가 되지 못한다(찾기는 비고, 요구는 오류 로그와 실패) */
SW_TEST_CASE( TagIDTest, OnlyDeclaredNamesBecomeTags )
{
    // 틀리면: 선언 없이 태그를 지어내면 오타 단언이, 대소문자를 구별하면 철자 단언이, 빈 태그가 유효하면 isValid 단언이 진다.
    const TagID rifle = test::declareTestTag( "TagIDTest.Weapon.Rifle" );
    SW_REQUIRE_TRUE( rifle.isValid() );
    SW_EXPECT_TRUE( TagRegistry::find( "TagIDTest.Weapon.Rifle" ) == rifle );
    SW_EXPECT_TRUE( TagRegistry::find( "tagidtest.weapon.RIFLE" ) == rifle );
    SW_EXPECT_EQUAL( string( "TagIDTest.Weapon.Rifle" ), string( rifle.getString() ) );
    SW_EXPECT_FALSE( TagID{}.isValid() );

    SW_EXPECT_FALSE( TagRegistry::find( "TagIDTest.Weapon.Rifel" ).has_value() );
    SW_EXPECT_LOG( "TagRegistry.Undeclared" );
    SW_EXPECT_FALSE( TagRegistry::resolve( "TagIDTest.Weapon.Rifel", "TagIDTest" ).has_value() );
}

/** @brief [TagIDTest] 조상 판정은 표의 부모 링크로 한다: 자신 · 부모 · 조부모는 참, 이름 앞부분만 같은 형제(`Weapons`)와 자식 쪽은 거짓이다 */
SW_TEST_CASE( TagIDTest, SubtagFollowsParentLinks )
{
    // 틀리면: 이름 글자의 접두로 가르면 `Weapons` 단언이, 부모 링크를 거꾸로 따라가면 부모 → 자식 단언이 진다.
    const TagID scoped   = test::declareTestTag( "TagIDTest.Weapon.Rifle.Scoped" );
    const TagID rifle    = test::declareTestTag( "TagIDTest.Weapon.Rifle" );
    const TagID weapon   = test::declareTestTag( "TagIDTest.Weapon" );
    const TagID weapons  = test::declareTestTag( "TagIDTest.Weapons" );
    SW_EXPECT_TRUE( scoped.isSubtagOf( scoped ) );
    SW_EXPECT_TRUE( scoped.isSubtagOf( rifle ) );
    SW_EXPECT_TRUE( scoped.isSubtagOf( weapon ) );
    SW_EXPECT_FALSE( weapon.isSubtagOf( rifle ) );
    SW_EXPECT_FALSE( weapons.isSubtagOf( weapon ) );
    SW_EXPECT_TRUE( TagRegistry::getParent( rifle ) == weapon );
    SW_EXPECT_FALSE( TagRegistry::getParent( TagRegistry::getParent( weapon ) ).isValid() );
}

/** @brief [TagIDTest] 선언 한 칸은 비지 않고 점을 담지 못한다 — 계층은 이름 글자가 아니라 선언의 나무(부모 태그)로 적는다 */
SW_TEST_CASE( TagIDTest, DeclarationNeedsPlainPart )
{
    SW_EXPECT_FALSE( TagRegistry::declare( TagID{}, "TagIDTestDotted.Part" ).has_value() );
    SW_EXPECT_FALSE( TagRegistry::declare( TagID{}, "" ).has_value() );
    SW_EXPECT_FALSE( TagRegistry::find( "TagIDTestDotted.Part" ).has_value() );
}

SW_TEST_FILE_END()
