// TagIDTest: 태그 등록 표 규칙. 선언된 이름만 태그가 되고(대소문자 무시), 부모 판정은 표의 부모 링크로 한다. 표 파일 읽기는 TagTableTest 가 본다.
// 이름 풀(hashed_string) 자체의 규칙은 StringTest.HashedStringFollowsFNameRules 가 본다.
#include "pch.h"

#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

namespace sw
{
    /** @struct TagRegistryTestAccess @brief `TagRegistry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TagRegistryTestAccess
    {
        static size_t getCount() { return TagRegistry::getCount(); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestTagID )

using namespace sw;

/** @brief [TagIDTest] 선언된 이름은 대소문자와 상관없이 같은 태그이고, 선언되지 않은 이름은 태그가 되지 못한다(찾기는 비고, 요구는 오류 로그와 실패) */
SW_TEST_CASE( TagIDTest, OnlyDeclaredNamesBecomeTags )
{
    // 틀리면: 선언 없이 태그를 지어내면 오타 단언이, 대소문자를 구별하면 철자 단언이, 빈 태그가 유효하면 isValid 단언이 진다.
    const TagID rifle = test::TestRunner::declareTestTag( "TagIDTest.Weapon.Rifle" );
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
    const TagID scoped   = test::TestRunner::declareTestTag( "TagIDTest.Weapon.Rifle.Scoped" );
    const TagID rifle    = test::TestRunner::declareTestTag( "TagIDTest.Weapon.Rifle" );
    const TagID weapon   = test::TestRunner::declareTestTag( "TagIDTest.Weapon" );
    const TagID weapons  = test::TestRunner::declareTestTag( "TagIDTest.Weapons" );
    SW_EXPECT_TRUE( scoped.isSubtagOf( scoped ) );
    SW_EXPECT_TRUE( scoped.isSubtagOf( rifle ) );
    SW_EXPECT_TRUE( scoped.isSubtagOf( weapon ) );
    SW_EXPECT_FALSE( weapon.isSubtagOf( rifle ) );
    SW_EXPECT_FALSE( weapons.isSubtagOf( weapon ) );
    SW_EXPECT_TRUE( TagRegistry::getParent( rifle ) == weapon );
    SW_EXPECT_FALSE( TagRegistry::getParent( TagRegistry::getParent( weapon ) ).isValid() );

    // 목록 판정(잠금 한 번)은 태그마다 `isSubtagOf` 를 부른 것과 같다
    const vector<TagID> listTag{ scoped, weapons };
    SW_EXPECT_TRUE( TagRegistry::containsSelfOrDescendant( listTag, weapon ) );
    SW_EXPECT_TRUE( TagRegistry::containsSelfOrDescendant( listTag, weapons ) );
    SW_EXPECT_FALSE( TagRegistry::containsSelfOrDescendant( vector<TagID>{ weapons }, weapon ) );
    SW_EXPECT_FALSE( TagRegistry::containsSelfOrDescendant( listTag, TagID{} ) );
}

/** @brief [TagIDTest] 선언 한 칸은 비지 않고 점을 담지 못한다 — 계층은 이름 글자가 아니라 선언의 나무(부모 태그)로 적는다 */
SW_TEST_CASE( TagIDTest, DeclarationNeedsPlainPart )
{
    SW_EXPECT_FALSE( TagRegistry::declare( TagID{}, "TagIDTestDotted.Part" ).has_value() );
    SW_EXPECT_FALSE( TagRegistry::declare( TagID{}, "" ).has_value() );
    SW_EXPECT_FALSE( TagRegistry::find( "TagIDTestDotted.Part" ).has_value() );
}

/** @brief [TagIDTest] 빈 이름의 철자 "None" 은 선언하지 못하고, 거절해도 표에 빈 철자 줄이 남지 않는다(다시 선언해도 같은 거절이다) */
SW_TEST_CASE( TagIDTest, ReservedEmptyNameIsRejected )
{
    // 틀리면: 이름 풀이 돌려준 빈 철자를 표에 담아 둘째 선언이 AlreadyExists 로 진다.
    const size_t countBefore = TagRegistryTestAccess::getCount();
    for ( const string_view reserved : { string_view( "None" ), string_view( "none" ), string_view( "None" ) } )
    {
        const expected<DeclaredNameResult<TagID>> declared = TagRegistry::declare( TagID{}, reserved );
        SW_REQUIRE_FALSE( declared.has_value() );
        SW_EXPECT_TRUE( declared.error().type() == Error::Type::InvalidArgument );
    }
    SW_EXPECT_EQUAL( countBefore, TagRegistryTestAccess::getCount() );
}

SW_TEST_FILE_END()
