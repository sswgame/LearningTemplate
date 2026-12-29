#include "pch.h"

#include "Dev/Engine/System/Console/SceneTreeRow.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSceneTreeRow )

using namespace sw;

namespace
{
    /** @struct SceneTreeRowTestAccess @brief `SceneTreeRow` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneTreeRowTestAccess
    {
        static constexpr const utf8* kTryParseLine = "tryParseLine";

        static optional<SceneTreeRow> tryParseLine( string_view line ) { return test::ReflectedMethod<optional<SceneTreeRow>( string_view )>::callStatic<SceneTreeRow>( kTryParseLine, line ); }
    };
} // namespace

// 이름에 칸 머리 글(` parent=`) · 공백 · 따옴표 · 탭 · 줄바꿈 · 역슬래시가 들어도 쓴 칸이 그대로 읽힌다 — 옛 답은 ` parent=` 를 뒤에서 찾아 이런 이름을 잘못 갈랐다.
SW_TEST_CASE( SceneTreeRowTest, NamesWithSeparatorsRoundTrip )
{
    SceneTreeRow written;
    written._objectID   = 42;
    written._name       = "Crate parent=Door active=0 \"big\"\tB\\C\nD";
    written._parentName = "Room 1 components=X";
    written._components = "TransformComponent,MeshComponent";
    written._bActive    = true;

    string reply;
    SceneTreeRow::appendHead( reply, 2 );
    written.appendLine( reply );
    SceneTreeRow unnamed; // 이름 없는 오브젝트 · 부모 없음은 빈 칸이다
    unnamed._objectID = 7;
    unnamed.appendLine( reply );
    SceneTreeRow::appendLimitReached( reply );

    const optional<vector<SceneTreeRow>> listRow = SceneTreeRow::tryParseReply( reply );
    SW_REQUIRE_TRUE( listRow.has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRow->size() );
    const SceneTreeRow& read = ( *listRow )[0];
    SW_EXPECT_EQUAL( uint64{ 42 }, read._objectID );
    SW_EXPECT_EQUAL( written._name, read._name );
    SW_EXPECT_EQUAL( written._parentName, read._parentName );
    SW_EXPECT_EQUAL( written._components, read._components );
    SW_EXPECT_TRUE( read._bActive );
    SW_EXPECT_EQUAL( uint64{ 7 }, ( *listRow )[1]._objectID );
    SW_EXPECT_TRUE( ( *listRow )[1]._name.empty() );
    SW_EXPECT_TRUE( ( *listRow )[1]._parentName.empty() );
    SW_EXPECT_FALSE( ( *listRow )[1]._bActive );
}

// 칸 수 · id · 켜짐 값 · 이스케이프가 틀린 줄은 읽지 않는다 — 다른 형식의 답을 조용히 빈 하이어라키로 읽지 않는다.
SW_TEST_CASE( SceneTreeRowTest, MalformedLinesAreRejected )
{
    SW_EXPECT_TRUE( SceneTreeRowTestAccess::tryParseLine( "1\tA\t\t1\tX" ).has_value() );
    SW_EXPECT_FALSE( SceneTreeRowTestAccess::tryParseLine( "1 A parent=- active=1 components=X" ).has_value() ); // 옛 형식
    SW_EXPECT_FALSE( SceneTreeRowTestAccess::tryParseLine( "1\tA\t\t1" ).has_value() );                          // 칸이 모자란다
    SW_EXPECT_FALSE( SceneTreeRowTestAccess::tryParseLine( "1\tA\t\t1\tX\tY" ).has_value() );                    // 칸이 남는다
    SW_EXPECT_FALSE( SceneTreeRowTestAccess::tryParseLine( "x\tA\t\t1\tX" ).has_value() );                       // id 가 수가 아니다
    SW_EXPECT_FALSE( SceneTreeRowTestAccess::tryParseLine( "1\tA\t\tyes\tX" ).has_value() );                     // 켜짐은 0 · 1
    SW_EXPECT_FALSE( SceneTreeRowTestAccess::tryParseLine( "1\tA\\q\t\t1\tX" ).has_value() );                    // 모르는 이스케이프
    SW_EXPECT_FALSE( SceneTreeRowTestAccess::tryParseLine( "1\tA\\\t\t1\tX" ).has_value() );                     // 칸 끝에 홀로 남은 역슬래시
    SW_EXPECT_FALSE( SceneTreeRow::tryParseReply( "objects 1\n1 A parent=- active=1 components=X\n" ).has_value() );
}

SW_TEST_FILE_END()
