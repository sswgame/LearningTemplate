// DestructionPreviewViewModelTest — 파괴 프로필 문서 열기 · 절 편집 · 깊이별 임계값 · 되돌리기 글 · 저장 왕복, 씬 없는 미리보기 명령(nogpu, 임시 파일).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Panels/Asset/Physics/Model/DestructionPreviewViewModel.h"

#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/World/Destruction/DestructionProfile.h"
#include "Engine/World/Destruction/DestructionState.h"
#include "Engine/World/Destruction/Fracture/FractureAsset.h"
#include "Engine/World/Destruction/Fracture/FractureSettings.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Asset/EditorScratchDomain.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDestructionPreviewViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct DestructionPreviewViewModelTestAccess @brief `DestructionPreviewViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DestructionPreviewViewModelTestAccess
    {
        static constexpr const utf8* kAppendOverlayLines = "appendOverlayLines";
        static constexpr const utf8* kMakeFractureOverrideText = "makeFractureOverrideText";

        static void             appendOverlayLines( const FractureAsset& asset, vector_reference<const BoneTransform> listPose, const DestructionState* pState, bool bPieces, bool bLinks, vector<DestructionPreviewViewModel::Line>& inoutListLine ) { test::ReflectedMethod<void( const FractureAsset&, vector_reference<const BoneTransform>, const DestructionState*, bool, bool, vector<DestructionPreviewViewModel::Line>& )>::callStatic<DestructionPreviewViewModel>( kAppendOverlayLines, asset, listPose, pState, bPieces, bLinks, inoutListLine ); }
        static expected<string> makeFractureOverrideText( const FractureSettings& base, int32 pieceCount, int32 seed ) { return test::ReflectedMethod<expected<string>( const FractureSettings&, int32, int32 )>::callStatic<DestructionPreviewViewModel>( kMakeFractureOverrideText, base, pieceCount, seed ); }
    };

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
        SW_EXPECT_TRUE( model.loadDocument( assetID ) == ReadResult::Read );
        return assetID;
    }

    /** @brief 형식이 @p TParams 인 절입니다. */
    template <typename TParams>
    const DestructionPreviewViewModel::ProfileSection& findSection()
    {
        const span<const DestructionPreviewViewModel::ProfileSection> listSection = DestructionPreviewViewModel::ProfileSection::getAll();
        size_t                                      index    = 0;
        while ( index + 1 < listSection.size() && listSection[index]._pGetType() != TParams::StaticType() )
        {
            ++index;
        }
        SW_EXPECT_TRUE( listSection[index]._pGetType() == TParams::StaticType() );
        return listSection[index];
    }

    /** @brief 형식이 @p TParams 인 절의 편집 사본입니다. */
    template <typename TParams>
    TParams* editSection( DestructionPreviewViewModel& model )
    {
        return static_cast<TParams*>( model.editSection( findSection<TParams>() ) );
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
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    (void)openTestProfile( domain, model, "open.destruction.xml" );
    SW_EXPECT_TRUE( string_view{ model.captureText() } == kProfileText );
    SW_REQUIRE_EQUAL( size_t{ 2 }, model.getStrainThresholdList().size() );
    SW_EXPECT_NEAR( 30.0f, model.getStrainThresholdList()[0], 1e-5f );
    const DestructionLinkParams* const pLinks = editSection<DestructionLinkParams>( model );
    SW_REQUIRE_NOT_NULL( pLinks );
    SW_EXPECT_NEAR( 120.0f, pLinks->_strength, 1e-5f );

    DestructionPreviewViewModel fresh;
    fresh.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    SW_EXPECT_TRUE( fresh.loadDocument( test::EditorScratchDomain::makeID( "not_there.destruction.xml" ) ) == ReadResult::Missing );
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
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    (void)openTestProfile( domain, model, "edit.destruction.xml" );
    const string before = model.captureText();

    DestructionLinkParams* const pLinks = editSection<DestructionLinkParams>( model );
    SW_REQUIRE_NOT_NULL( pLinks );
    pLinks->_strength = 150.0f; // 속성 격자는 편집 사본을 제자리에서 고친 뒤 알린다
    model.commitSection( findSection<DestructionLinkParams>() );

    const string after = model.captureText();
    SW_EXPECT_FALSE( after == before );
    SW_EXPECT_NEAR( 150.0f, readProfile( after )._link._strength, 1e-5f );
    SW_EXPECT_NEAR( 20000.0f, readProfile( after )._link._supportStrength, 1e-2f );
    SW_EXPECT_TRUE( after.find( "나무 상자" ) != string::npos );
    SW_EXPECT_TRUE( after.find( "impulseToStrain=\"0.8\"" ) != string::npos );
    SW_EXPECT_TRUE( after.find( "thresholds=\"30 25\"" ) != string::npos );
    SW_EXPECT_TRUE( after.find( DestructionProfile::kNetworkElement ) == string::npos );

    model.commitSection( findSection<DestructionLinkParams>() ); // 바뀐 것이 없으면 글도 그대로다
    SW_EXPECT_EQUAL( after, model.captureText() );

    SW_REQUIRE_TRUE( model.applyText( before ) );
    SW_EXPECT_EQUAL( before, model.captureText() );
    SW_EXPECT_NEAR( 120.0f, editSection<DestructionLinkParams>( model )->_strength, 1e-5f );
}

/** @brief [DestructionPreviewViewModelTest] 적지 않은 절을 처음 고치면 그 원소가 생긴다 — 고친 값이 다시 읽힌다 */
SW_TEST_CASE( DestructionPreviewViewModelTest, EditingAnUnwrittenSectionAddsItsElement )
{
    const test::EditorScratchDomain domain;
    DestructionPreviewViewModel     model;
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    (void)openTestProfile( domain, model, "network.destruction.xml" );
    DestructionNetworkParams* const pNetwork = editSection<DestructionNetworkParams>( model );
    SW_REQUIRE_NOT_NULL( pNetwork );
    pNetwork->_poseRate = 20.0f;
    model.commitSection( findSection<DestructionNetworkParams>() );
    SW_EXPECT_NEAR( 20.0f, readProfile( model.captureText() )._network._poseRate, 1e-5f );
}

/** @brief [DestructionPreviewViewModelTest] 깊이별 임계값 — 값 고치기 · 깊이 더하기 · 빼기가 원문에 가고, 0 이하 값과 마지막 하나 빼기는 받지 않는다 */
SW_TEST_CASE( DestructionPreviewViewModelTest, StrainThresholdsEditAddAndRemove )
{
    const test::EditorScratchDomain domain;
    DestructionPreviewViewModel     model;
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    (void)openTestProfile( domain, model, "strain.destruction.xml" );

    model.setStrainThreshold( 1, 40.0f );
    SW_EXPECT_NEAR( 40.0f, readProfile( model.captureText() )._listStrainThreshold[1], 1e-5f );
    const string edited = model.captureText();
    model.setStrainThreshold( 1, 0.0f );  // 0 이하는 프로필이 읽지 않는다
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
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    (void)openTestProfile( domain, model, "refuse.destruction.xml" );
    SW_EXPECT_LOG( "Destruction.ElementRepeated" );
    SW_EXPECT_LOG( "DestructionPreview.UndoSnapshotUnreadable" );
    SW_EXPECT_FALSE( model.applyText( R"(<DestructionProfile><Links strength="1"/><Links strength="2"/></DestructionProfile>)" ) );
    SW_EXPECT_TRUE( string_view{ model.captureText() } == kProfileText );
    SW_EXPECT_NEAR( 120.0f, editSection<DestructionLinkParams>( model )->_strength, 1e-5f );
}

/** @brief [DestructionPreviewViewModelTest] 저장 왕복 — 고친 문서를 저장하고 그 파일을 다시 열어 저장하면 같은 바이트다(읽기가 저장한 값을 잃거나 바꾸지 않는다) */
SW_TEST_CASE( DestructionPreviewViewModelTest, SavedProfileRoundTripsToTheSameBytes )
{
    const test::EditorScratchDomain domain;
    DestructionPreviewViewModel     model;
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    const string             assetID  = openTestProfile( domain, model, "roundtrip.destruction.xml" );
    const optional<DiskPath> diskPath = EditorPaths::resolveWritePath( assetID );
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
    reopened.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    SW_REQUIRE_TRUE( reopened.loadDocument( assetID ) == ReadResult::Read );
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
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    model.editSubjectMeshPath() = "dev/editor/models/fracture/crate_medium.mesh";
    model.commitSubjectMeshPath();
    model.syncSubject( nullptr, "engine/destruction/wood.destruction.xml" );
    model.applyImpact( nullptr );
    DestructionPreviewViewModel::State state;
    state._pieceCount = 99;
    model.gatherPreview( nullptr, state );
    SW_EXPECT_TRUE( state._bHasSubject == SW_FALSE );
    SW_EXPECT_EQUAL( 0u, state._pieceCount );

    SW_EXPECT_FALSE( model.isBottomAnchored() );
    model.setBottomAnchored( true );
    SW_EXPECT_TRUE( model.isBottomAnchored() );

    vector<DestructionPreviewViewModel::Line> listLine;
    model.editDrawPieces() = SW_TRUE;
    model.collectOverlayLines( nullptr, listLine ); // 대상이 없으면 겹쳐 그릴 것도 없다
    SW_EXPECT_TRUE( listLine.empty() );
}

/**
 * @brief [DestructionPreviewViewModelTest] 겹쳐 그리기 선분 — 조각마다 상자 모서리 열둘, 연결마다 무게 중심을 잇는 선 하나다. 조각이 날아가면 선이 그 자리로 따라가고, 사라진 조각과 그 연결은 그리지 않는다
 * @details 변이: 자세를 무시하고 메시 공간 자리 그대로 그리면 옮긴 조각의 연결 끝이 제자리라 높이 단언이 진다.
 */
SW_TEST_CASE( DestructionPreviewViewModelTest, OverlayLinesFollowThePiecePoses )
{
    // 한 변 1 m 상자 둘이 x 로 맞닿았다(잎 둘 + 루트, 연결 하나)
    FractureAsset asset;
    asset._graph._leafCount = 2;
    asset._graph._listNode.resize( 3 );
    asset._graph._listNode[0]._centroid = float3{ 0.5f, 0.5f, 0.5f };
    asset._graph._listNode[1]._centroid = float3{ 1.5f, 0.5f, 0.5f };
    asset._graph._listLink.push_back( FractureGraph::Link{ 0, 1, 1.0f } );
    asset._listPiece.resize( 2 );
    asset._listPiece[0]._boundsMax = float3{ 1.0f, 1.0f, 1.0f };
    asset._listPiece[1]._boundsMin = float3{ 1.0f, 0.0f, 0.0f };
    asset._listPiece[1]._boundsMax = float3{ 2.0f, 1.0f, 1.0f };

    // 상태를 시작하기 전(자세 없음) — 쪼개기 전 자리다
    const vector<BoneTransform>    listNoPose;
    vector<DestructionPreviewViewModel::Line> listLine;
    DestructionPreviewViewModelTestAccess::appendOverlayLines( asset, listNoPose, nullptr, true, true, listLine );
    SW_REQUIRE_EQUAL( size_t{ 25 }, listLine.size() ); // 12 × 2 + 1
    SW_EXPECT_TRUE( listLine[0]._bLink == SW_FALSE );
    SW_EXPECT_TRUE( listLine.back()._bLink == SW_TRUE );
    SW_EXPECT_NEAR( 0.5f, listLine.back()._from._x, 1e-5f );
    SW_EXPECT_NEAR( 1.5f, listLine.back()._to._x, 1e-5f );

    // 둘째 조각이 2 m 위로 날아갔다(회전 없음 — 본 이동은 무게 중심 + 옮긴 양이다)
    vector<BoneTransform> listPose( 2 );
    listPose[0]._translation = asset._graph._listNode[0]._centroid;
    listPose[1]._translation = asset._graph._listNode[1]._centroid + float3{ 0.0f, 2.0f, 0.0f };
    listLine.clear();
    DestructionPreviewViewModelTestAccess::appendOverlayLines( asset, listPose, nullptr, false, true, listLine );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLine.size() );
    SW_EXPECT_NEAR( 0.5f, listLine[0]._from._y, 1e-5f );
    SW_EXPECT_NEAR( 2.5f, listLine[0]._to._y, 1e-5f );
    listLine.clear();
    DestructionPreviewViewModelTestAccess::appendOverlayLines( asset, listPose, nullptr, true, false, listLine );
    SW_REQUIRE_EQUAL( size_t{ 24 }, listLine.size() );
    float32 highest = 0.0f;
    for ( const DestructionPreviewViewModel::Line& line : listLine )
    {
        highest = line._to._y > highest ? line._to._y : highest;
    }
    SW_EXPECT_NEAR( 3.0f, highest, 1e-5f ); // 옮긴 상자의 윗면

    // 사라진 파편(배율 0)은 상자도 연결도 그리지 않는다
    listPose[1]._scale = float3{ 0.0f, 0.0f, 0.0f };
    listLine.clear();
    DestructionPreviewViewModelTestAccess::appendOverlayLines( asset, listPose, nullptr, true, true, listLine );
    SW_EXPECT_EQUAL( size_t{ 12 }, listLine.size() );
}

/**
 * @brief [DestructionPreviewViewModelTest] 다시 쪼개기의 임포트 예외 글 — 조각 수 · 시드만 바꾸고 나머지 설정은 그대로이며, 모든 칸을 적어 임포터의 읽기로 같은 값이 돌아온다. 1 보다 작은 값 · 상한 밖은 거절한다
 * @details 변이: 기본값과 같은 칸을 빼면(`writeProperties`) 폴더 규칙의 조각 수 위에 겹쳐 읽을 때 기본값 16 으로 되돌릴 수 없다 — `pieces` 키 단언이 진다.
 */
SW_TEST_CASE( DestructionPreviewViewModelTest, FractureOverrideTextCarriesEveryField )
{
    FractureSettings base;
    base._pattern       = FracturePattern::Clustered;
    base._volume        = FractureVolume::Hull;
    base._clusterRadius = 0.8f;
    base._listLevelCount.push_back( 4 );
    const expected<string> text = DestructionPreviewViewModelTestAccess::makeFractureOverrideText( base, 24, 7 );
    SW_REQUIRE_TRUE( text.has_value() );
    const PropertyReadResult<FractureSettings> read = JSONFields::readText<FractureSettings>( *text, "DestructionPreviewViewModelTest" );
    SW_REQUIRE_TRUE( read._bValid );
    SW_EXPECT_EQUAL( 24u, read._value._pieceCount );
    SW_EXPECT_EQUAL( uint64{ 7 }, read._value._seed );
    SW_EXPECT_TRUE( read._value._pattern == FracturePattern::Clustered );
    SW_EXPECT_TRUE( read._value._volume == FractureVolume::Hull );
    SW_EXPECT_NEAR( 0.8f, read._value._clusterRadius, 1e-5f );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read._value._listLevelCount.size() );
    SW_EXPECT_EQUAL( base._arrSliceCount[0], read._value._arrSliceCount[0] );

    const FractureSettings defaults{};
    const expected<string> defaultText = DestructionPreviewViewModelTestAccess::makeFractureOverrideText( defaults, static_cast<int32>( defaults._pieceCount ), static_cast<int32>( defaults._seed ) );
    SW_REQUIRE_TRUE( defaultText.has_value() );
    SW_EXPECT_TRUE( defaultText->find( "\"pieces\"" ) != string::npos );

    SW_EXPECT_FALSE( DestructionPreviewViewModelTestAccess::makeFractureOverrideText( base, 0, 7 ).has_value() );
    SW_EXPECT_FALSE( DestructionPreviewViewModelTestAccess::makeFractureOverrideText( base, 24, 0 ).has_value() );
    SW_EXPECT_FALSE( DestructionPreviewViewModelTestAccess::makeFractureOverrideText( base, static_cast<int32>( FractureSettings::kMaxPieceCount ) + 1, 7 ).has_value() );
}

/** @brief [DestructionPreviewViewModelTest] 대상 메시를 정하기 전에는 다시 쪼갤 원본이 없다 — 서비스를 찾지 않고 상태 줄에 까닭을 두고 거절한다 */
SW_TEST_CASE( DestructionPreviewViewModelTest, RebuildingTheFractureNeedsASubject )
{
    DestructionPreviewViewModel model;
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    SW_EXPECT_FALSE( model.rebuildFracture() );
    SW_EXPECT_FALSE( model.getStatus().empty() );
}

SW_TEST_FILE_END()
