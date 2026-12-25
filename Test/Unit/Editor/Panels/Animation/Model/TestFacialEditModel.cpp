// FacialEditModelTest — 얼굴 리그 편집 모델: 포즈 표와 타깃 가중 편집 · 되돌리기 원문, 복사 · 빼기, 저장한 파일을 런타임 로더가 그대로 읽는지(데이터 왕복),
// 규칙을 어긴 리그를 열지도 쓰지도 않는지, 비즘 트랙에서 문지른 시각의 비즘을 고르는지(nogpu, 임시 파일).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Panels/Animation/Model/FacialEditModel.h"

#include "Engine/Animation/Facial/FacialRig.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Common/Asset/EditorScratchDomain.h"

SW_TEST_FILE_BEGIN( TestFacialEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct FacialEditModelTestInternal
    {
        /// @brief 표정 하나(Happy — 타깃 둘)와 비즘 둘(sil, AA — 타깃 하나)의 리그입니다.
        static constexpr string_view kRig = "<!-- 시험 리그 -->\n"
                                            "<FacialRig>\n"
                                            "\t<_listExpression>\n"
                                            "\t\t<FacialPose _name=\"Happy\">\n"
                                            "\t\t\t<_listTarget>\n"
                                            "\t\t\t\t<FacialTargetWeight _target=\"smile\" _weight=\"1.0\" />\n"
                                            "\t\t\t\t<FacialTargetWeight _target=\"mouthWide\" _weight=\"0.3\" />\n"
                                            "\t\t\t</_listTarget>\n"
                                            "\t\t</FacialPose>\n"
                                            "\t</_listExpression>\n"
                                            "\t<_listViseme>\n"
                                            "\t\t<FacialPose _name=\"sil\" />\n"
                                            "\t\t<FacialPose _name=\"AA\">\n"
                                            "\t\t\t<_listTarget>\n"
                                            "\t\t\t\t<FacialTargetWeight _target=\"jawOpen\" _weight=\"1.0\" />\n"
                                            "\t\t\t</_listTarget>\n"
                                            "\t\t</FacialPose>\n"
                                            "\t</_listViseme>\n"
                                            "</FacialRig>\n";

        /** @brief 케이스 도메인의 @p pFileName 에 리그 글 @p text 를 쓰고 그 에셋 id 를 돌려줍니다. */
        static string writeRig( const test::EditorScratchDomain& domain, const utf8* pFileName, string_view text )
        {
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), text ).has_value() );
            return test::EditorScratchDomain::makeID( pFileName );
        }

        static string readDisk( const test::EditorScratchDomain& domain, const utf8* pFileName )
        {
            string text;
            SW_EXPECT_TRUE( FileUtil::readTextFile( domain.makeDiskPath( pFileName ), text ).has_value() );
            return text;
        }
    };
} // namespace

/**
 * @brief [FacialEditModelTest] 포즈 표가 표정 줄 다음에 비즘 줄이고, 타깃 가중을 고치면 그 값만 원문에 쓰이며, 앞 원문을 적용하면 앞 값 · 뒤 원문이면 뒤 값인지 검증
 * @details 되돌리기 단계는 문서 패널이 원문으로 쥔다(`captureText` · `applyText`) — 적용 뒤에도 고른 포즈와 타깃 줄이 문서를 따라야 한다.
 */
SW_TEST_CASE( FacialEditModelTest, TargetWeightEditFollowsTheUndoText )
{
    using Internal = FacialEditModelTestInternal;
    const test::EditorScratchDomain domain;
    const string                    assetID = Internal::writeRig( domain, "edit.facial.xml", Internal::kRig );

    FacialEditModel model;
    SW_REQUIRE_TRUE( model.loadDocument( assetID ) == ToolAssetLoadResult::Loaded );
    SW_REQUIRE_TRUE( model.isEditable() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, model.getPoseRows().size() );
    SW_EXPECT_TRUE( model.getPoseRows()[0]._kind == FacialPoseKind::Expression );
    SW_EXPECT_TRUE( model.getPoseRows()[2]._kind == FacialPoseKind::Viseme );
    SW_EXPECT_EQUAL( 1u, model.getPoseRows()[2]._listIndex ); // 비즘 목록 안의 번호
    SW_EXPECT_TRUE( model.getTargetRows().empty() );          // 고른 포즈가 없다

    model.togglePose( 0 );
    SW_REQUIRE_EQUAL( size_t{ 2 }, model.getTargetRows().size() );
    SW_EXPECT_NEAR( 1.0f, model.getTargetRows()[0]._weight, 1e-6f );

    const string before = model.captureText();
    model.setTargetWeight( 0, 0.25f );
    SW_EXPECT_NEAR( 0.25f, model.getTargetRows()[0]._weight, 1e-6f );
    SW_EXPECT_NEAR( 0.3f, model.getTargetRows()[1]._weight, 1e-6f );
    const string after = model.captureText();
    SW_EXPECT_FALSE( before == after );
    SW_EXPECT_TRUE( StringUtil::contains( after, "시험 리그", TextCase::Exact ) ); // 고치지 않은 글(주석)은 그대로다
    model.setTargetWeight( 7, 0.5f );                                                // 없는 타깃 — 아무것도 고치지 않는다
    SW_EXPECT_TRUE( model.captureText() == after );

    SW_REQUIRE_TRUE( model.applyText( before ) ); // 되돌리기
    SW_EXPECT_EQUAL( 0, model.getSelectedPose() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, model.getTargetRows().size() );
    SW_EXPECT_NEAR( 1.0f, model.getTargetRows()[0]._weight, 1e-6f );
    SW_REQUIRE_TRUE( model.applyText( after ) ); // 다시 하기
    SW_EXPECT_NEAR( 0.25f, model.getTargetRows()[0]._weight, 1e-6f );
    (void)FileUtil::removeFile( domain.makeDiskPath( "edit.facial.xml" ) );
}

/** @brief [FacialEditModelTest] 복사가 같은 목록의 바로 뒤에 `<이름>_copy` 를 놓고 그것을 고르며, 목록의 마지막 하나는 빼지 않는지 검증(새 포즈는 복사로만 만든다) */
SW_TEST_CASE( FacialEditModelTest, DuplicateAndRemoveKeepOnePosePerList )
{
    using Internal = FacialEditModelTestInternal;
    const test::EditorScratchDomain domain;
    const string                    assetID = Internal::writeRig( domain, "poses.facial.xml", Internal::kRig );

    FacialEditModel model;
    SW_REQUIRE_TRUE( model.loadDocument( assetID ) == ToolAssetLoadResult::Loaded );
    model.togglePose( 0 ); // Happy — 표정은 하나뿐이다
    SW_EXPECT_FALSE( model.canRemoveSelectedPose() );
    model.removeSelectedPose();
    SW_EXPECT_EQUAL( size_t{ 3 }, model.getPoseRows().size() );

    model.duplicateSelectedPose();
    SW_REQUIRE_EQUAL( size_t{ 4 }, model.getPoseRows().size() );
    SW_EXPECT_EQUAL( 1, model.getSelectedPose() );
    SW_EXPECT_TRUE( string_view{ model.getPoseRows()[1]._name } == "Happy_copy" );
    SW_EXPECT_TRUE( model.getPoseRows()[1]._kind == FacialPoseKind::Expression );
    SW_EXPECT_EQUAL( size_t{ 2 }, model.getTargetRows().size() ); // 복사본의 타깃

    SW_EXPECT_TRUE( model.canRemoveSelectedPose() );
    model.removeSelectedPose();
    SW_EXPECT_EQUAL( size_t{ 3 }, model.getPoseRows().size() );
    SW_EXPECT_EQUAL( ListSelection::kNone, model.getSelectedPose() );
    SW_EXPECT_TRUE( model.getTargetRows().empty() );
    (void)FileUtil::removeFile( domain.makeDiskPath( "poses.facial.xml" ) );
}

/**
 * @brief [FacialEditModelTest] 저장한 리그를 런타임 로더(`FacialRig`)가 고친 값으로 읽고, 다시 열어 저장하면 같은 바이트인지 검증(데이터 왕복)
 */
SW_TEST_CASE( FacialEditModelTest, SavedRigIsWhatTheRuntimeReads )
{
    using Internal = FacialEditModelTestInternal;
    const test::EditorScratchDomain domain;
    const string                    assetID = Internal::writeRig( domain, "saved.facial.xml", Internal::kRig );

    AssetWriter     writer;
    FacialEditModel model;
    SW_REQUIRE_TRUE( model.loadDocument( assetID ) == ToolAssetLoadResult::Loaded );
    model.togglePose( 2 ); // 비즘 AA
    model.setTargetWeight( 0, 0.5f );
    SW_REQUIRE_TRUE( model.saveDocument( writer ) );

    const string saved = Internal::readDisk( domain, "saved.facial.xml" );
    FacialRig    rig;
    SW_REQUIRE_TRUE( rig.loadFromDetachedText( saved, "saved rig" ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, rig.getVisemes().size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, rig.getVisemes()[1]._listTarget.size() );
    SW_EXPECT_NEAR( 0.5f, rig.getVisemes()[1]._listTarget[0]._weight, 1e-6f );
    SW_REQUIRE_EQUAL( size_t{ 1 }, rig.getExpressions().size() );
    SW_EXPECT_NEAR( 1.0f, rig.getExpressions()[0]._listTarget[0]._weight, 1e-6f ); // 고치지 않은 포즈

    FacialEditModel reopened;
    SW_REQUIRE_TRUE( reopened.loadDocument( assetID ) == ToolAssetLoadResult::Loaded );
    SW_REQUIRE_TRUE( reopened.saveDocument( writer ) );
    SW_EXPECT_TRUE( Internal::readDisk( domain, "saved.facial.xml" ) == saved );
    (void)FileUtil::removeFile( domain.makeDiskPath( "saved.facial.xml" ) );
}

/** @brief [FacialEditModelTest] 런타임 로더가 못 읽는 리그(겹친 포즈 이름)는 열지 않고, 앞에 연 문서가 그대로인지 검증 */
SW_TEST_CASE( FacialEditModelTest, RigBreakingARuleIsNotOpened )
{
    using Internal = FacialEditModelTestInternal;
    SW_EXPECT_LOG( "FacialRig.FacialRigEntryNeeds" );
    constexpr string_view           kSameNames = "<FacialRig><_listExpression><FacialPose _name=\"Happy\" /><FacialPose _name=\"Happy\" /></_listExpression></FacialRig>";
    const test::EditorScratchDomain domain;
    const string                    validID     = Internal::writeRig( domain, "valid.facial.xml", Internal::kRig );
    const string                    sameNamesID = Internal::writeRig( domain, "same_names.facial.xml", kSameNames );

    FacialEditModel model;
    SW_REQUIRE_TRUE( model.loadDocument( validID ) == ToolAssetLoadResult::Loaded );
    SW_EXPECT_TRUE( model.loadDocument( sameNamesID ) == ToolAssetLoadResult::Malformed );
    SW_EXPECT_TRUE( model.isEditable() );
    SW_EXPECT_EQUAL( size_t{ 3 }, model.getPoseRows().size() ); // 앞 문서 그대로
    (void)FileUtil::removeFile( domain.makeDiskPath( "valid.facial.xml" ) );
    (void)FileUtil::removeFile( domain.makeDiskPath( "same_names.facial.xml" ) );
}

/** @brief [FacialEditModelTest] 편집으로 규칙을 어긴 리그(복사본을 원본 이름으로 바꿈)는 저장하지 않고 파일이 그대로인지 검증 — 쓰면 이 창도 그 파일을 다시 열지 못한다 */
SW_TEST_CASE( FacialEditModelTest, RuleBreakingEditIsNotSaved )
{
    using Internal = FacialEditModelTestInternal;
    SW_EXPECT_LOG( "FacialRig.FacialRigEntryNeeds" );
    const test::EditorScratchDomain domain;
    const string                    assetID = Internal::writeRig( domain, "renamed.facial.xml", Internal::kRig );

    FacialEditModel model;
    SW_REQUIRE_TRUE( model.loadDocument( assetID ) == ToolAssetLoadResult::Loaded );
    model.togglePose( 0 );
    model.duplicateSelectedPose();
    FacialPose* const pCopy = static_cast<FacialPose*>( model.editSelectedPose() );
    SW_REQUIRE_TRUE( pCopy != nullptr );
    pCopy->_name = hashed_string( "Happy" );
    model.commitPoseProperty( FacialPose::StaticType()->requireCodeProperty( hashed_string( "_name" ) ) );
    SW_EXPECT_TRUE( string_view{ model.getPoseRows()[1]._name } == "Happy" );

    AssetWriter writer;
    SW_EXPECT_FALSE( model.saveDocument( writer ) );
    SW_EXPECT_TRUE( string_view{ Internal::readDisk( domain, "renamed.facial.xml" ) } == Internal::kRig );
    (void)FileUtil::removeFile( domain.makeDiskPath( "renamed.facial.xml" ) );
}

/**
 * @brief [FacialEditModelTest] 음성 경로로 그 비즘 트랙을 읽고, 문지른 시각에서 무음(첫 비즘)이 아닌 가장 큰 비즘을 고르며, 시각을 트랙 길이로 자르는지 검증
 */
SW_TEST_CASE( FacialEditModelTest, TrackTimePicksTheStrongestNonSilentViseme )
{
    constexpr string_view kTrack = "<VisemeTrack _frameRate=\"10\"><_listViseme><item>sil</item><item>AA</item><item>EE</item></_listViseme>"
                                   "<_listFrame><Frame>1,0,0</Frame><Frame>0.4,0.6,0</Frame><Frame>0.2,0.1,0.7</Frame></_listFrame></VisemeTrack>";
    const test::EditorScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( domain.makeDiskPath( "voice" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "voice/line.visemes.xml" ), kTrack ).has_value() );

    FacialEditModel model;
    model.setTrackTime( 0.1f ); // 읽은 트랙이 없다
    SW_EXPECT_EQUAL( 0u, model.getTrackFrameCount() );
    SW_EXPECT_NEAR( 0.0f, model.getTrackTime(), 1e-6f );

    model.editVoicePath() = test::EditorScratchDomain::makeID( "voice/line.wav" ); // 트랙은 음성 곁의 같은 이름이다
    model.loadVoiceTrack();
    SW_REQUIRE_EQUAL( 3u, model.getTrackFrameCount() );
    SW_EXPECT_EQUAL( 0u, model.getTrackViseme() ); // 시각 0 은 무음뿐이다
    model.setTrackTime( 0.1f );
    SW_EXPECT_EQUAL( 1u, model.getTrackViseme() );
    SW_EXPECT_TRUE( string_view{ model.getTrackVisemeName() } == "AA" );
    model.setTrackTime( 0.2f );
    SW_EXPECT_EQUAL( 2u, model.getTrackViseme() );
    SW_EXPECT_TRUE( string_view{ model.getTrackVisemeName() } == "EE" );
    model.setTrackTime( 99.0f );
    SW_EXPECT_NEAR( 0.3f, model.getTrackTime(), 1e-5f ); // 세 프레임 · 10 fps
    (void)FileUtil::removeFile( domain.makeDiskPath( "voice/line.visemes.xml" ) );
}

SW_TEST_FILE_END()
