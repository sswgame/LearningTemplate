// RetargetProfileEditModelTest — 리타깃 프로파일 창의 편집 연산은 모델이 이름과 함께 알린다(감사 E-16): 연산 한 번 → 알림 한 번, 문서 바꾸기(되돌리기 글 `applyText`)는 알리지 않는다.
#include "pch.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/RetargetProfileEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRetargetProfileEditModel )

using namespace sw;
using namespace sw::editor;

/** @brief [RetargetProfileEditModelTest] 같은 이름 짝짓기 켜기 한 번은 알림 한 번("Retarget same names")이고, 문서를 통째로 바꾸는 것은 편집이 아니다 */
SW_TEST_CASE( RetargetProfileEditModelTest, SetterNotifiesOnceAndUndoTextDoesNot )
{
    uint32                     count{ 0 };
    string                     lastLabel;
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count, &lastLabel]( string_view label )
    {
        ++count;
        lastLabel = string{ label };
    } ) };
    RetargetProfileEditModel   model;
    model.setDocumentEditRecorder( recorder );
    SW_REQUIRE_TRUE( model.applyText( model.captureText() ) );
    SW_EXPECT_EQUAL( count, 0u );
    model.setMapSameNames( true );
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( lastLabel == "Retarget same names" );
    SW_EXPECT_TRUE( model.getProfile().shouldMapSameNames() );
}

/** @brief [RetargetProfileEditModelTest] 되돌리기 글은 프로필을 되돌리고 바뀐 횟수를 올린다(창이 그것으로 칸을 다시 맞춘다). 읽지 못한 글은 프로필 · 횟수를 그대로 두고 상태 줄에 알린다 */
SW_TEST_CASE( RetargetProfileEditModelTest, UndoTextRestoresTheProfileOrKeepsIt )
{
    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_EXPECT_LOG( "Xml.ParseFailed" );
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) };
    RetargetProfileEditModel   model;
    model.setDocumentEditRecorder( recorder );
    const string before      = model.captureText();
    const uint32 loadCount   = model.getLoadCount();
    model.setMapSameNames( model.getProfile().shouldMapSameNames() == false );
    const bool bMapSameNames = model.getProfile().shouldMapSameNames();
    SW_REQUIRE_TRUE( model.applyText( before ) );
    SW_EXPECT_FALSE( model.getProfile().shouldMapSameNames() == bMapSameNames );
    SW_EXPECT_EQUAL( loadCount + 1, model.getLoadCount() );

    SW_EXPECT_TRUE( model.getStatus().empty() );
    SW_EXPECT_FALSE( model.applyText( "<RetargetProfile" ) );
    SW_EXPECT_FALSE( model.getStatus().empty() );
    SW_EXPECT_EQUAL( loadCount + 1, model.getLoadCount() );
    SW_EXPECT_EQUAL( before, model.captureText() );
}

/** @brief [RetargetProfileEditModelTest] 파일 읽기가 거절할 편집 중 상태(본 없는 사슬 · 반만 고른 루트 짝)도 되돌리기가 돌려준다 */
SW_TEST_CASE( RetargetProfileEditModelTest, UndoTextRestoresAnUnfinishedProfile )
{
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) };
    RetargetProfileEditModel   model;
    model.setDocumentEditRecorder( recorder );
    vector<RetargetChain> listChain;
    listChain.push_back( RetargetChain{ hashed_string( "Spine" ), {}, {}, false } );
    model.setChains( std::move( listChain ) );
    model.setRootAndPelvis( hashed_string( "root" ), hashed_string{}, hashed_string{}, hashed_string{} );
    const string unfinished = model.captureText();

    model.setChains( {} );
    model.setRootAndPelvis( hashed_string{}, hashed_string{}, hashed_string{}, hashed_string{} );
    SW_REQUIRE_TRUE( model.applyText( unfinished ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, model.getProfile().getChains().size() );
    SW_EXPECT_TRUE( model.getProfile().getSourceRoot() == hashed_string( "root" ) );
    SW_EXPECT_EQUAL( unfinished, model.captureText() );
}

/** @brief [RetargetProfileEditModelTest] 목표 자세 끌기는 끄는 동안 알림이 여러 번 와도 놓을 때 되돌리기 한 단계다(상호작용 구간 — `EditSnapshotHistory::bindBaseline`) */
SW_TEST_CASE( RetargetProfileEditModelTest, PoseDragIsOneUndoStep )
{
    CommandStack stack{
        UndoBufferLimit{ 128u, 1ull << 20 }
    };
    RetargetProfileEditModel    model;
    EditInteraction             interaction{ EditInteraction::Continuous };
    uint32                      notifyCount{ 0 };
    EditSnapshotHistory<string> history{ stack };
    history.bindBaseline( SW_DELEGATE_LAMBDA( UndoRecorder::InteractionDelegate, [&interaction, &notifyCount]()
    {
        ++notifyCount; // 기록이 알림마다 한 번 읽는다
        return interaction;
    } ) );
    EditSnapshotHistory<string>::Source source;
    source._capture = SW_DELEGATE_LAMBDA( Delegate<string()>, [&model]()
    { return model.getProfile().toXML(); } );
    source._apply   = SW_DELEGATE_LAMBDA( Delegate<bool( const string& )>, []( const string& )
    { return false; } ); // 이 테스트는 되돌리지 않는다
    history.selectSource( std::move( source ) );
    model.setDocumentEditRecorder( history.getEditRecorder() );

    for ( uint32 frameIndex = 1; frameIndex <= 5; ++frameIndex ) // 끄는 프레임마다 자세 사본을 넣는다(창의 `drawTargetPoseRows` 와 같다)
    {
        vector<RetargetPoseBone> listPose;
        listPose.push_back( RetargetPoseBone{
            hashed_string( "spine" ), EulerAngles::fromDegrees( float3{ static_cast<float32>( frameIndex ), 0.0f, 0.0f } ) } );
        model.setTargetPose( std::move( listPose ) );
    }
    SW_EXPECT_EQUAL( notifyCount, 5u );
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 0 } );
    interaction = EditInteraction::Commit;
    history.flush();
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 1 } );
}

SW_TEST_FILE_END()
