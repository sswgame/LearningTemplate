// CollisionResponseEditModelTest — 충돌 응답 격자 편집: 칸을 고치면 원문(주석 · 자산 줄 보존)에 기본과 다른 줄만 남고, 다시 읽은 표가 그 응답을 내며, 원문 단계로 되돌아간다.
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Editor/Panels/Asset/Physics/Model/CollisionResponseEditModel.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestCollisionResponseEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct CollisionResponseEditModelTestAccess @brief `CollisionResponseEditModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CollisionResponseEditModelTestAccess
    {
        static constexpr const utf8* kDocumentField = "_document";

        static const string& getText( const CollisionResponseEditModel& self ) { return test::ReflectedFieldRead::readReference<CollisionResponseDocument>( self, kDocumentField )._text; }
    };
} // namespace

/** @brief [CollisionResponseEditModelTest] 칸 복사 · 붙여넣기(R13) — 응답의 글은 왕복하고, 응답이 아닌 글은 읽지 않는다 */
SW_TEST_CASE( CollisionResponseEditModelTest, ResponseTextRoundTrips )
{
    for ( const CollisionResponse response : { CollisionResponse::Ignore, CollisionResponse::Overlap, CollisionResponse::Block } )
    {
        CollisionResponse parsed = response == CollisionResponse::Block ? CollisionResponse::Ignore : CollisionResponse::Block;
        SW_EXPECT_TRUE( CollisionResponseEditModel::parseResponse( EnumNameCache::getEnumName( response ), parsed ) );
        SW_EXPECT_TRUE( parsed == response );
    }
    CollisionResponse parsed = CollisionResponse::Overlap;
    SW_EXPECT_TRUE( CollisionResponseEditModel::parseResponse( " Block\n", parsed ) );
    SW_EXPECT_FALSE( CollisionResponseEditModel::parseResponse( "3.5", parsed ) );
    SW_EXPECT_TRUE( parsed == CollisionResponse::Block );
}

namespace
{
    struct CollisionResponseEditModelTestInternal
    {
        static const utf8* getText()
        {
            return R"(<!-- 시험 표 -->
<PhysicsSettings _maxBodyCount="64" _maxBodyPairCount="64" _maxContactCount="64" _tempAllocatorBytes="65536" _maxDebrisBodyCount="8" _streamingFloorProbeDistance="1" _defaultMaterial="Default">
 <_listChannel>
  <CollisionChannelDef _name="Solid" _type="Object" _defaultResponse="Block" />
  <CollisionChannelDef _name="Look" _type="Trace" _defaultResponse="Ignore" />
 </_listChannel>
 <_listProfile>
  <CollisionProfileDef _name="Wall" _objectChannel="Solid" />
  <CollisionProfileDef _name="Glass" _objectChannel="Solid">
   <_listResponse>
    <CollisionResponseDef _channel="Look" _response="Block" />
   </_listResponse>
  </CollisionProfileDef>
 </_listProfile>
 <_listMaterial>
  <PhysicsMaterialDef _name="Default" />
 </_listMaterial>
 <_listGroundQueryLayer>
  <item>Wall</item>
 </_listGroundQueryLayer>
</PhysicsSettings>
)";
        }
    };
} // namespace

/** @brief [CollisionResponseEditModelTest] 줄 없는 프로필의 칸을 고치면 응답 목록과 줄을 더하고, 기본으로 돌리면 줄을 빼며, 주석은 그대로다 */
SW_TEST_CASE( CollisionResponseEditModelTest, CellEditWritesOnlyNonDefaultLines )
{
    CollisionResponseEditModel model;
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    SW_REQUIRE_TRUE( model.applyText( CollisionResponseEditModelTestInternal::getText() ) );
    SW_EXPECT_TRUE( model.getResponse( 0, 1 ) == CollisionResponse::Ignore ); // Wall · Look — 채널 기본
    SW_EXPECT_TRUE( model.isDefaultResponse( 0, 1 ) );
    SW_EXPECT_TRUE( model.getResponse( 1, 1 ) == CollisionResponse::Block ); // Glass · Look — 적힌 줄

    SW_REQUIRE_TRUE( model.setResponse( 0, 0, CollisionResponse::Overlap ) ); // Wall · Solid
    SW_EXPECT_TRUE( model.getResponse( 0, 0 ) == CollisionResponse::Overlap );
    SW_EXPECT_FALSE( model.isDefaultResponse( 0, 0 ) );
    SW_EXPECT_TRUE( model.getPhysicsSettings().makeCollisionLayers().getResponse( 0, 1 ) == CollisionResponse::Overlap ); // Wall 이 Solid 에 겹침 — Glass 와의 쌍도 약한 쪽
    SW_EXPECT_TRUE( CollisionResponseEditModelTestAccess::getText( model ).find( "<!-- 시험 표 -->" ) != string::npos );

    SW_EXPECT_FALSE( model.setResponse( 0, 0, CollisionResponse::Overlap ) ); // 같은 값
    SW_REQUIRE_TRUE( model.setResponse( 1, 1, CollisionResponse::Ignore ) );  // 기본으로 — 줄을 뺀다
    SW_EXPECT_TRUE( model.isDefaultResponse( 1, 1 ) );
    SW_REQUIRE_TRUE( model.cycleResponse( 0, 0 ) ); // 겹침 → 무시
    SW_EXPECT_TRUE( model.getResponse( 0, 0 ) == CollisionResponse::Ignore );
    SW_REQUIRE_TRUE( model.cycleResponse( 0, 0 ) ); // 무시 → 막음(기본) — 줄을 뺀다
    SW_EXPECT_TRUE( model.isDefaultResponse( 0, 0 ) );
}

/** @brief [CollisionResponseEditModelTest] 휠클릭 되돌리기(R10): 적힌 칸은 채널 기본으로 돌아가 줄이 빠지고, 이미 기본인 칸 · 범위 밖은 아무 일도 하지 않는다 */
SW_TEST_CASE( CollisionResponseEditModelTest, ResetReturnsCellToChannelDefault )
{
    CollisionResponseEditModel model;
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    SW_REQUIRE_TRUE( model.applyText( CollisionResponseEditModelTestInternal::getText() ) );
    SW_REQUIRE_TRUE( model.resetResponse( 1, 1 ) ); // Glass · Look — 적힌 막음 → 채널 기본 무시
    SW_EXPECT_TRUE( model.isDefaultResponse( 1, 1 ) );
    SW_EXPECT_TRUE( model.getResponse( 1, 1 ) == CollisionResponse::Ignore );
    SW_EXPECT_FALSE( model.resetResponse( 1, 1 ) );
    SW_EXPECT_FALSE( model.resetResponse( 0, 0 ) );
    SW_EXPECT_FALSE( model.resetResponse( 9, 9 ) );

    // 기본값과 같은 값을 적어 둔 줄도 되돌리면 빠진다
    const string text = StringUtil::replace( CollisionResponseEditModelTestInternal::getText(), "_response=\"Block\" />", "_response=\"Ignore\" />" );
    SW_REQUIRE_TRUE( model.applyText( text ) );
    SW_EXPECT_FALSE( model.isDefaultResponse( 1, 1 ) );
    SW_REQUIRE_TRUE( model.resetResponse( 1, 1 ) );
    SW_EXPECT_TRUE( model.isDefaultResponse( 1, 1 ) );
}

/** @brief [CollisionResponseEditModelTest] 되돌리기 원문 단계: 고치기 전 원문을 적용하면 표가 처음 응답으로 돌아간다 */
SW_TEST_CASE( CollisionResponseEditModelTest, UndoTextRestoresTheTable )
{
    CollisionResponseEditModel model;
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    SW_REQUIRE_TRUE( model.applyText( CollisionResponseEditModelTestInternal::getText() ) );
    const string before = model.captureText();
    SW_REQUIRE_TRUE( model.setResponse( 1, 0, CollisionResponse::Ignore ) );
    SW_EXPECT_TRUE( model.getResponse( 1, 0 ) == CollisionResponse::Ignore );
    SW_REQUIRE_TRUE( model.applyText( before ) );
    SW_EXPECT_TRUE( model.getResponse( 1, 0 ) == CollisionResponse::Block );
    SW_EXPECT_EQUAL( before, model.captureText() );
}

/** @brief [CollisionResponseEditModelTest] 읽지 못하는 되돌리기 원문은 오류로 알리고 열린 원문 · 표를 그대로 둔다 — 빈 표로 갈면 저장이 물리 설정 파일을 비운다 */
SW_TEST_CASE( CollisionResponseEditModelTest, UnreadableUndoTextKeepsTheTable )
{
    CollisionResponseEditModel model;
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    SW_REQUIRE_TRUE( model.applyText( CollisionResponseEditModelTestInternal::getText() ) );
    const string before = model.captureText();
    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_EXPECT_LOG( "AssetCondition.NotXML" ); // `_when` 이 있는 깨진 XML 은 조건 단계가 먼저 읽다 진다
    SW_EXPECT_LOG( "CollisionResponseEditModel.UndoSnapshotUnreadable" );
    SW_EXPECT_FALSE( model.applyText( "<PhysicsSettings><_when" ) );
    SW_EXPECT_EQUAL( before, model.captureText() );
    SW_EXPECT_EQUAL( size_t( 2 ), model.getPhysicsSettings()._listProfile.size() );
}

SW_TEST_FILE_END()
