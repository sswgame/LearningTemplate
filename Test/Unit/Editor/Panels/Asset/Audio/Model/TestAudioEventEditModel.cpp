#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Panels/Asset/Audio/Model/AudioEventEditModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Editor/Base/Asset/EditorScratchDomain.h"

SW_TEST_FILE_BEGIN( TestAudioEventEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    void addEvent( AudioEventEditModel& model, const utf8* pName )
    {
        AudioEventDef event;
        event._name = hashed_string( pName );
        model.editLibrary()._listEvent.push_back( event );
    }

    /** @brief 편집 알림을 세는 창구입니다(문서 패널 대신). */
    struct AudioEventEditModelTestRecorder
    {
        uint32               _count{ 0 };
        DocumentEditRecorder _recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [this]( string_view )
        { ++_count; } ) };
    };
} // namespace

SW_TEST_CASE( AudioEventEditModelTest, RemoveSelectsTheFirstEventAndNotifiesTheEdit )
{
    AudioEventEditModelTestRecorder recorder;
    AudioEventEditModel             model;
    model.setDocumentEditRecorder( recorder._recorder );
    addEvent( model, "a" );
    addEvent( model, "b" );
    model.selectEvent( hashed_string( "b" ) );
    SW_EXPECT_TRUE( model.removeEvent() );
    SW_EXPECT_TRUE( model.getEventName() == hashed_string( "a" ) );
    SW_EXPECT_EQUAL( recorder._count, 1u );
}

SW_TEST_CASE( AudioEventEditModelTest, RemovingAnUnknownEventChangesNothing )
{
    AudioEventEditModelTestRecorder recorder;
    AudioEventEditModel             model;
    model.setDocumentEditRecorder( recorder._recorder );
    addEvent( model, "a" );
    model.selectEvent( hashed_string( "missing" ) );
    SW_EXPECT_FALSE( model.removeEvent() );
    SW_EXPECT_EQUAL( recorder._count, 0u );
}

SW_TEST_CASE( AudioEventEditModelTest, DuplicateSelectsTheCopy )
{
    AudioEventEditModelTestRecorder recorder;
    AudioEventEditModel             model;
    model.setDocumentEditRecorder( recorder._recorder );
    addEvent( model, "a" );
    model.selectEvent( hashed_string( "a" ) );
    model.duplicateEvent();
    SW_EXPECT_FALSE( model.getEventName() == hashed_string( "a" ) );
    SW_EXPECT_TRUE( model.findEvent() != nullptr );
    SW_EXPECT_EQUAL( recorder._count, 1u );
}

SW_TEST_CASE( AudioEventEditModelTest, EndDropsTheCopy )
{
    AudioEventEditModelTestRecorder recorder;
    AudioEventEditModel             model;
    model.setDocumentEditRecorder( recorder._recorder );
    addEvent( model, "a" );
    model.end();
    SW_EXPECT_FALSE( model.isEditingAny() );
    SW_EXPECT_TRUE( model.getLibrary()._listEvent.empty() );
    SW_EXPECT_TRUE( model.captureText().empty() ); // 고치는 중이 아니면 되돌릴 글이 없다
    SW_EXPECT_FALSE( model.applyText( "<AudioEventLibrary/>" ) );
}

/** @brief [AudioEventEditModelTest] 같은 라이브러리를 다시 읽으면 고치던 이벤트가 그대로고, 다른 라이브러리를 읽으면 이벤트 고름을 비운다 */
SW_TEST_CASE( AudioEventEditModelTest, ReloadKeepsTheEventAndAnotherLibraryClearsIt )
{
    constexpr string_view kLibrary = R"(<AudioEventLibrary><_listEvent>
        <AudioEventDef _name="Step" _bus="sfx"><_listClip><AudioClipEntry _path="a.ogg" /></_listClip></AudioEventDef>
        <AudioEventDef _name="Fire" _bus="sfx"><_listClip><AudioClipEntry _path="b.ogg" /></_listClip></AudioEventDef>
    </_listEvent></AudioEventLibrary>)";
    const test::EditorScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "one.audioevents.xml" ), kLibrary ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "two.audioevents.xml" ), kLibrary ).has_value() );
    AudioEventEditModel model;
    SW_REQUIRE_TRUE( model.loadDocument( test::EditorScratchDomain::makeID( "one.audioevents.xml" ) ) == ReadResult::Read );
    model.selectEvent( hashed_string( "Fire" ) );
    SW_REQUIRE_TRUE( model.loadDocument( test::EditorScratchDomain::makeID( "one.audioevents.xml" ) ) == ReadResult::Read );
    SW_EXPECT_TRUE( model.getEventName() == hashed_string( "Fire" ) );
    SW_REQUIRE_TRUE( model.loadDocument( test::EditorScratchDomain::makeID( "two.audioevents.xml" ) ) == ReadResult::Read );
    SW_EXPECT_TRUE( model.getEventName().empty() );
}

/** @brief [AudioEventEditModelTest] 워커가 읽어 둔 라이브러리로 문서를 열고(게임 스레드는 파일을 다시 읽지 않는다), 그다음 읽기는 디스크를 다시 읽습니다 */
SW_TEST_CASE( AudioEventEditModelTest, PreparedReadIsWhatTheDocumentOpens )
{
    constexpr string_view kOneEvent = R"(<AudioEventLibrary><_listEvent>
        <AudioEventDef _name="Step" _bus="sfx"><_listClip><AudioClipEntry _path="a.ogg" /></_listClip></AudioEventDef>
    </_listEvent></AudioEventLibrary>)";
    constexpr string_view kTwoEvents = R"(<AudioEventLibrary><_listEvent>
        <AudioEventDef _name="Step" _bus="sfx"><_listClip><AudioClipEntry _path="a.ogg" /></_listClip></AudioEventDef>
        <AudioEventDef _name="Fire" _bus="sfx"><_listClip><AudioClipEntry _path="b.ogg" /></_listClip></AudioEventDef>
    </_listEvent></AudioEventLibrary>)";
    const test::EditorScratchDomain domain;
    const string                    documentID = test::EditorScratchDomain::makeID( "prepared.audioevents.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "prepared.audioevents.xml" ), kOneEvent ).has_value() );

    AudioEventEditModel        model;
    EditorDocumentPreparedRead prepared;
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&model, &documentID, &prepared]()
    { return model.prepareRead( documentID, prepared ); } ) );
    SW_REQUIRE_TRUE( prepared._baseline.has_value() );
    SW_EXPECT_TRUE( prepared._baseline->getHash() != 0 ); // 저장이 견줄 기준은 워커가 읽기 앞에 잰다

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "prepared.audioevents.xml" ), kTwoEvents ).has_value() );
    SW_REQUIRE_TRUE( model.loadDocument( documentID ) == ReadResult::Read );
    SW_EXPECT_EQUAL( size_t{ 1 }, model.getLibrary()._listEvent.size() );
    SW_REQUIRE_TRUE( prepared._text.has_value() );
    SW_EXPECT_EQUAL( model.captureText(), *prepared._text ); // 되돌리기 기준으로 쓰는 글이다

    SW_REQUIRE_TRUE( model.loadDocument( documentID ) == ReadResult::Read );
    SW_EXPECT_EQUAL( size_t{ 2 }, model.getLibrary()._listEvent.size() );
}

SW_TEST_FILE_END()
