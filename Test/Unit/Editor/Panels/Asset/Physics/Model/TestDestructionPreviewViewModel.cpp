// DestructionPreviewViewModelTest — 파괴 프로필 문서 열기 · 절 편집 · 깊이별 임계값 · 되돌리기 글 · 저장 왕복, 씬 없는 미리보기 명령(nogpu, 임시 파일).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Panels/Asset/Physics/Model/DestructionPreviewViewModel.h"

#include "Engine/World/Destruction/DestructionProfile.h"

#include "Foundation/Reflection/TypeInfo.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Common/Asset/EditorScratchDomain.h"

SW_TEST_FILE_BEGIN( TestDestructionPreviewViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /// @brief 테스트 프로필입니다 — 주석 하나, 깊이별 임계값 둘, `<Network>` 는 적지 않았다(엔진의 나무 프로필과 같은 꼴).
    constexpr string_view kProfileText = "<!-- 나무 상자 -->\n"
                                         "<DestructionProfile density=\"600\" physicsMaterial=\"Wood\">\n"
                                         "  <Strain thresholds=\"30 25\"/>\n"
                                         "  <Links strength=\"120\" supportStrength=\"20000\"/>\n"
                                         "  <Impact impulseToStrain=\"0.8\" minImpulse=\"15\" radius=\"0.3\"/>\n"
                                         "</DestructionProfile>\n";

    /** @brief 도메인에 테스트 프로필을 쓰고 모델에 엽니다. 연 문서의 에셋 id 를 돌려줍니다. */
    string openTestProfile( const test::EditorScratchDomain& domain, DestructionPreviewViewModel& model, const utf8* pFileName )
    {
        SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), kProfileText ).has_value() );
        const string assetID = test::EditorScratchDomain::makeID( pFileName );
        SW_EXPECT_TRUE( model.loadDocument( assetID ) == ToolAssetLoadResult::Loaded );
        return assetID;
    }

    /** @brief 문서 글 @p text 를 프로필로 읽습니다(읽히지 않으면 케이스 실패). */
    DestructionProfile readProfile( const string& text )
    {
        DestructionProfile profile;
        SW_EXPECT_TRUE( profile.loadFromDetachedText( text, "test" ) );
        return profile;
    }
} // namespace

/** @brief [DestructionPreviewViewModelTest] 프로필 경로만 문서로 받는다 — 다른 데이터 파일 · 파쇄 에셋은 아니다 */
SW_TEST_CASE( DestructionPreviewViewModelTest, OnlyProfilePathsAreDocuments )
{
    SW_EXPECT_TRUE( DestructionPreviewViewModel::isProfilePath( "engine/destruction/wood.destruction.xml" ) );
    SW_EXPECT_FALSE( DestructionPreviewViewModel::isProfilePath( "dev/engine/physics/samples/chain.physics.xml" ) );
    SW_EXPECT_FALSE( DestructionPreviewViewModel::isProfilePath( "dev/editor/models/fracture/crate_medium.fracture" ) );
}

/** @brief [DestructionPreviewViewModelTest] 연 문서는 파일 글 그대로이고 편집 사본이 그 값을 든다. 없는 파일은 기본값의 새 문서다 */
SW_TEST_CASE( DestructionPreviewViewModelTest, OpensTheFileTextAndMissingIsANewDocument )
{
    const test::EditorScratchDomain domain;
    DestructionPreviewViewModel     model;
    (void)openTestProfile( domain, model, "open.destruction.xml" );
    SW_EXPECT_TRUE( string_view{ model.captureText() } == kProfileText );
    SW_REQUIRE_EQUAL( size_t{ 2 }, model.getStrainThresholdList().size() );
    SW_EXPECT_NEAR( 30.0f, model.getStrainThresholdList()[0], 1e-5f );
    const DestructionLinkParams* const pLinks = static_cast<const DestructionLinkParams*>( model.editSection( DestructionProfileSection::Links ) );
    SW_REQUIRE_NOT_NULL( pLinks );
    SW_EXPECT_NEAR( 120.0f, pLinks->_strength, 1e-5f );
    SW_EXPECT_TRUE( model.getSectionType( DestructionProfileSection::Links ) == DestructionLinkParams::StaticType() );

    DestructionPreviewViewModel fresh;
    SW_EXPECT_TRUE( fresh.loadDocument( test::EditorScratchDomain::makeID( "not_there.destruction.xml" ) ) == ToolAssetLoadResult::Missing );
    const DestructionProfile defaults{};
    const DestructionProfile created = readProfile( fresh.captureText() );
    SW_EXPECT_NEAR( defaults._root._density, created._root._density, 1e-3f );
    SW_EXPECT_EQUAL( defaults._listStrainThreshold.size(), fresh.getStrainThresholdList().size() );
}

/**
 * @brief [DestructionPreviewViewModelTest] 절 하나를 고치면 그 원소만 다시 쓰인다 — 주석 · 다른 절의 글은 그대로이고, 적지 않은 절(`<Network>`)이 생기지 않는다.
 *        고치기 전 글을 적용하면(되돌리기) 편집 사본도 돌아온다
 */
SW_TEST_CASE( DestructionPreviewViewModelTest, EditingASectionRewritesOnlyThatElement )
{
    const test::EditorScratchDomain domain;
    DestructionPreviewViewModel     model;
    (void)openTestProfile( domain, model, "edit.destruction.xml" );
    const string before = model.captureText();

    DestructionLinkParams* const pLinks = static_cast<DestructionLinkParams*>( model.editSection( DestructionProfileSection::Links ) );
    SW_REQUIRE_NOT_NULL( pLinks );
    const PropertyInfo* const pStrength = DestructionLinkParams::StaticType()->findProperty( hashed_string( "_strength" ) );
    SW_REQUIRE_NOT_NULL( pStrength );
    pLinks->_strength = 150.0f; // 속성 격자는 편집 사본을 제자리에서 고친 뒤 알린다
    model.commitLinksProperty( *pStrength );

    const string after = model.captureText();
    SW_EXPECT_FALSE( after == before );
    SW_EXPECT_NEAR( 150.0f, readProfile( after )._link._strength, 1e-5f );
    SW_EXPECT_NEAR( 20000.0f, readProfile( after )._link._supportStrength, 1e-2f );
    SW_EXPECT_TRUE( after.find( "나무 상자" ) != string::npos );
    SW_EXPECT_TRUE( after.find( "impulseToStrain=\"0.8\"" ) != string::npos );
    SW_EXPECT_TRUE( after.find( "thresholds=\"30 25\"" ) != string::npos );
    SW_EXPECT_TRUE( after.find( DestructionProfile::kNetworkElement ) == string::npos );

    model.commitLinksProperty( *pStrength ); // 바뀐 것이 없으면 글도 그대로다
    SW_EXPECT_EQUAL( after, model.captureText() );

    SW_REQUIRE_TRUE( model.applyText( before ) );
    SW_EXPECT_EQUAL( before, model.captureText() );
    SW_EXPECT_NEAR( 120.0f, static_cast<const DestructionLinkParams*>( model.editSection( DestructionProfileSection::Links ) )->_strength, 1e-5f );
}

/** @brief [DestructionPreviewViewModelTest] 적지 않은 절을 처음 고치면 그 원소가 생긴다 — 고친 값이 다시 읽힌다 */
SW_TEST_CASE( DestructionPreviewViewModelTest, EditingAnUnwrittenSectionAddsItsElement )
{
    const test::EditorScratchDomain domain;
    DestructionPreviewViewModel     model;
    (void)openTestProfile( domain, model, "network.destruction.xml" );
    DestructionNetworkParams* const pNetwork = static_cast<DestructionNetworkParams*>( model.editSection( DestructionProfileSection::Network ) );
    SW_REQUIRE_NOT_NULL( pNetwork );
    const PropertyInfo* const pPoseRate = DestructionNetworkParams::StaticType()->findProperty( hashed_string( "_poseRate" ) );
    SW_REQUIRE_NOT_NULL( pPoseRate );
    pNetwork->_poseRate = 20.0f;
    model.commitNetworkProperty( *pPoseRate );
    SW_EXPECT_NEAR( 20.0f, readProfile( model.captureText() )._network._poseRate, 1e-5f );
}

/** @brief [DestructionPreviewViewModelTest] 깊이별 임계값 — 값 고치기 · 깊이 더하기 · 빼기가 원문에 가고, 0 이하 값과 마지막 하나 빼기는 받지 않는다 */
SW_TEST_CASE( DestructionPreviewViewModelTest, StrainThresholdsEditAddAndRemove )
{
    const test::EditorScratchDomain domain;
    DestructionPreviewViewModel     model;
    (void)openTestProfile( domain, model, "strain.destruction.xml" );

    model.setStrainThreshold( 1, 40.0f );
    SW_EXPECT_NEAR( 40.0f, readProfile( model.captureText() )._listStrainThreshold[1], 1e-5f );
    const string edited = model.captureText();
    model.setStrainThreshold( 1, 0.0f ); // 0 이하는 프로필이 읽지 않는다
    model.setStrainThreshold( 7, 10.0f ); // 없는 깊이
    SW_EXPECT_EQUAL( edited, model.captureText() );

    model.addStrainThreshold();
    SW_REQUIRE_EQUAL( size_t{ 3 }, readProfile( model.captureText() )._listStrainThreshold.size() );
    SW_EXPECT_NEAR( 40.0f, model.getStrainThresholdList()[2], 1e-5f ); // 더 깊은 묶음이 쓰던 값(마지막 값) 그대로다

    model.removeStrainThreshold();
    model.removeStrainThreshold();
    SW_EXPECT_EQUAL( size_t{ 1 }, model.getStrainThresholdList().size() );
    model.removeStrainThreshold(); // 마지막 하나는 남긴다
    SW_EXPECT_EQUAL( size_t{ 1 }, readProfile( model.captureText() )._listStrainThreshold.size() );
}

/** @brief [DestructionPreviewViewModelTest] 읽히지 않는 되돌리기 글은 적용하지 않는다 — 열린 원문 · 편집 사본이 그대로다 */
SW_TEST_CASE( DestructionPreviewViewModelTest, UnreadableUndoTextIsRefused )
{
    const test::EditorScratchDomain domain;
    DestructionPreviewViewModel     model;
    (void)openTestProfile( domain, model, "refuse.destruction.xml" );
    SW_EXPECT_LOG( "Destruction.ElementRepeated" );
    SW_EXPECT_LOG( "DestructionPreview.UndoSnapshotUnreadable" );
    SW_EXPECT_FALSE( model.applyText( R"(<DestructionProfile><Links strength="1"/><Links strength="2"/></DestructionProfile>)" ) );
    SW_EXPECT_TRUE( string_view{ model.captureText() } == kProfileText );
    SW_EXPECT_NEAR( 120.0f, static_cast<const DestructionLinkParams*>( model.editSection( DestructionProfileSection::Links ) )->_strength, 1e-5f );
}

/** @brief [DestructionPreviewViewModelTest] 저장 왕복 — 고친 문서를 저장하고 그 파일을 다시 열어 저장하면 같은 바이트다(읽기가 저장한 값을 잃거나 바꾸지 않는다) */
SW_TEST_CASE( DestructionPreviewViewModelTest, SavedProfileRoundTripsToTheSameBytes )
{
    const test::EditorScratchDomain domain;
    DestructionPreviewViewModel     model;
    const string                    assetID  = openTestProfile( domain, model, "roundtrip.destruction.xml" );
    const optional<DiskPath>        diskPath = EditorPaths::resolveWritePath( assetID );
    SW_REQUIRE_TRUE( diskPath.has_value() );
    model.setStrainThreshold( 0, 45.5f );
    model.addStrainThreshold();

    AssetWriter writer{ AssetWriteBaseline::Captured };
    string      baseline;
    SW_REQUIRE_TRUE( writer.readText( *diskPath, baseline ) ); // 쓰기 문이 읽은 파일의 기준을 든다
    SW_REQUIRE_TRUE( model.saveDocument( writer, *diskPath ) );
    string firstSave;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( *diskPath, firstSave ).has_value() );

    DestructionPreviewViewModel reopened;
    SW_REQUIRE_TRUE( reopened.loadDocument( assetID ) == ToolAssetLoadResult::Loaded );
    SW_REQUIRE_EQUAL( size_t{ 3 }, reopened.getStrainThresholdList().size() );
    SW_EXPECT_NEAR( 45.5f, reopened.getStrainThresholdList()[0], 1e-4f );
    SW_REQUIRE_TRUE( reopened.saveDocument( writer, *diskPath ) );
    string secondSave;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( *diskPath, secondSave ).has_value() );
    SW_EXPECT_EQUAL( firstSave, secondSave );
}

/** @brief [DestructionPreviewViewModelTest] 씬이 없으면 미리보기 명령은 아무것도 하지 않고 대상이 없다고 답한다. 앵커를 바꾸면 값이 바뀐다 */
SW_TEST_CASE( DestructionPreviewViewModelTest, NoSceneHasNoSubject )
{
    DestructionPreviewViewModel model;
    model.editSubjectMeshPath() = "dev/editor/models/fracture/crate_medium.mesh";
    model.commitSubjectMeshPath();
    model.syncSubject( nullptr, "engine/destruction/wood.destruction.xml" );
    model.applyImpact( nullptr );
    DestructionPreviewState state;
    state._pieceCount = 99;
    model.gatherPreview( nullptr, state );
    SW_EXPECT_TRUE( state._bHasSubject == SW_FALSE );
    SW_EXPECT_EQUAL( 0u, state._pieceCount );

    SW_EXPECT_FALSE( model.isBottomAnchored() );
    model.setBottomAnchored( true );
    SW_EXPECT_TRUE( model.isBottomAnchored() );
}

SW_TEST_FILE_END()
