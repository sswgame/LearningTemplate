// VFXPreviewViewModelTest — 미리보기 자동 갱신의 내용 해시 비교(nogpu, 임시 파일).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Panels/VFX/Model/VFXPreviewViewModel.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Common/Asset/EditorScratchDomain.h"

SW_TEST_FILE_BEGIN( TestVFXPreviewViewModel )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [VFXPreviewViewModelTest] 처음 본 내용은 바뀐 것이고, 그대로면 아니며, 저장으로 내용이 바뀌면 다시 바뀐 것이다 — 같은 크기로 곧바로 다시 쓴 저장도(도장이 같을 수 있다).
 *        같은 내용으로 다시 쓰면 바뀐 것이 아니다. 지운 파일은 다시 읽을 것이 없다
 */
SW_TEST_CASE( VFXPreviewViewModelTest, ContentHashDetectsASave )
{
    const AbsolutePath path = test::makeScratchPath( "fire.vfx.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<VFXEffectDef />" ).has_value() );
    uint64 hash = 0;
    SW_EXPECT_TRUE( VFXPreviewViewModel::updateContentHash( path, hash ) );
    SW_EXPECT_FALSE( VFXPreviewViewModel::updateContentHash( path, hash ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<VFXEffectDef _note=\"saved by the catalog editor\" />" ).has_value() );
    SW_EXPECT_TRUE( VFXPreviewViewModel::updateContentHash( path, hash ) );
    SW_EXPECT_FALSE( VFXPreviewViewModel::updateContentHash( path, hash ) );

    // 같은 크기 — 같은 틱이면 (크기, 쓰기 시각) 도장이 같다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<VFXEffectDef _note=\"saved by the catalog editoR\" />" ).has_value() );
    SW_EXPECT_TRUE( VFXPreviewViewModel::updateContentHash( path, hash ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<VFXEffectDef _note=\"saved by the catalog editoR\" />" ).has_value() );
    SW_EXPECT_FALSE( VFXPreviewViewModel::updateContentHash( path, hash ) );

    // 없는 파일의 해시는 0(못 읽음)이다 — 스트림 해시(ContentHash::computeFileStream)는 크기를 조용히 물어 로그 없이 NotFound 값을 돌려준다.
    SW_EXPECT_FALSE( VFXPreviewViewModel::updateContentHash( test::makeScratchPath( "missing.vfx.xml" ), hash ) );
}

/** @brief [VFXPreviewViewModelTest] 읽지 못한 파일은 감시 번호를 소비하지 않는다 — 소비하면 같은 저장을 다시 보지 않아 다음 변경까지 자동 갱신이 멈춘다 */
SW_TEST_CASE( VFXPreviewViewModelTest, UnreadableFileKeepsTheChangeSerial )
{
    const AbsolutePath path = test::makeScratchPath( "writing.vfx.xml" );
    (void)FileUtil::removeFile( path );
    uint64 seenSerial = 0;
    uint64 hash       = 0;
    SW_EXPECT_FALSE( VFXPreviewViewModel::pollContentChange( path, 1, seenSerial, hash ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, seenSerial );

    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<VFXEffectDef />" ).has_value() );
    SW_EXPECT_TRUE( VFXPreviewViewModel::pollContentChange( path, 1, seenSerial, hash ) ); // 같은 번호로 다시 본다
    SW_EXPECT_EQUAL( uint64{ 1 }, seenSerial );
    SW_EXPECT_FALSE( VFXPreviewViewModel::pollContentChange( path, 1, seenSerial, hash ) );
}

/** @brief [VFXPreviewViewModelTest] 편집 사본을 열지 못한 효과는 저장하지 않는다 — 사본의 원문이 빈 글이라 저장하면 효과 파일이 비워진다 */
SW_TEST_CASE( VFXPreviewViewModelTest, UnopenedEditCopyIsNeverSaved )
{
    SW_EXPECT_LOG( "VFXPreview.EditCopyNotRead" );
    SW_EXPECT_LOG( "ReflectedXMLDocument.SaveRefused" ); // 거절은 편집 사본의 주인 `ReflectedXMLDocument::saveToFile` 이 한다
    constexpr string_view kEffect = "<VFXEffectDef><_listEmitter>"
                                    "<VFXEmitterDef _name=\"Sparks\" _texturePath=\"game/vfx/spark.dds\" _loopMode=\"Loop\" _maxParticles=\"8\" _duration=\"1\" _spawnRate=\"8\" _lifetimeMin=\"1\" _lifetimeMax=\"1\">"
                                    "<_sizeOverLife><_listKey><FloatCurveKey _time=\"0\" _value=\"1\"/></_listKey></_sizeOverLife>"
                                    "<_colorOverLife><_red><_listKey><FloatCurveKey _time=\"0\" _value=\"1\"/></_listKey></_red>"
                                    "<_green><_listKey><FloatCurveKey _time=\"0\" _value=\"1\"/></_listKey></_green>"
                                    "<_blue><_listKey><FloatCurveKey _time=\"0\" _value=\"1\"/></_listKey></_blue>"
                                    "<_alpha><_listKey><FloatCurveKey _time=\"0\" _value=\"1\"/></_listKey></_alpha></_colorOverLife>"
                                    "</VFXEmitterDef></_listEmitter></VFXEffectDef>";
    constexpr string_view           kBroken = "<VFXEffectDef";
    const test::EditorScratchDomain domain;
    const AbsolutePath              path    = domain.makeDiskPath( "unopened.vfx.xml" );
    const string                    assetID = test::EditorScratchDomain::makeID( "unopened.vfx.xml" ); // 공유 캐시는 OS 경로를 거절한다(`AssetIO.OSPathRejected`)
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, kEffect ).has_value() );
    // 캐시가 앞 판을 쥐고 있으면 디스크의 글만 깨진다 — 표는 서지만 편집 사본은 열리지 않는다.
    const shared_ptr<const VFXEffectDef> pHeld = SharedAssetCache<VFXEffectDef>::acquire( assetID ).snapshot();
    SW_REQUIRE_TRUE( pHeld != nullptr );

    VFXPreviewViewModel model;
    SW_REQUIRE_TRUE( model.loadDocument( assetID ) == ToolAssetLoadResult::Loaded );
    SW_REQUIRE_TRUE( model.isEditable() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, kBroken ).has_value() );
    SW_REQUIRE_TRUE( model.loadDocument( assetID ) == ToolAssetLoadResult::Loaded );
    SW_EXPECT_FALSE( model.isEditable() );

    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_FALSE( model.saveDocument( writer ) );
    string onDisk;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, onDisk ).has_value() );
    SW_EXPECT_TRUE( string_view{ onDisk } == kBroken );
    (void)FileUtil::removeFile( path );
}

/** @brief [VFXPreviewViewModelTest] 격리는 토글이다 — 한 방출기만 켜고, 같은 방출기를 다시 누르거나 음수면 모두 켠다 */
SW_TEST_CASE( VFXPreviewViewModelTest, SoloTogglesOneEmitter )
{
    VFXPreviewViewModel model;
    SW_EXPECT_EQUAL( VFXPreviewViewModel::kNoSolo, model.getSoloEmitter() );
    SW_EXPECT_TRUE( VFXPreviewViewModel::computeEmitterEnabled( model.getSoloEmitter(), 0 ) );
    SW_EXPECT_TRUE( VFXPreviewViewModel::computeEmitterEnabled( model.getSoloEmitter(), 3 ) );

    model.toggleSolo( 1 );
    SW_EXPECT_EQUAL( 1, model.getSoloEmitter() );
    SW_EXPECT_FALSE( VFXPreviewViewModel::computeEmitterEnabled( model.getSoloEmitter(), 0 ) );
    SW_EXPECT_TRUE( VFXPreviewViewModel::computeEmitterEnabled( model.getSoloEmitter(), 1 ) );

    model.toggleSolo( 0 ); // 다른 방출기 — 그 방출기로 옮긴다
    SW_EXPECT_EQUAL( 0, model.getSoloEmitter() );
    model.toggleSolo( 0 ); // 같은 방출기 — 푼다
    SW_EXPECT_EQUAL( VFXPreviewViewModel::kNoSolo, model.getSoloEmitter() );
    model.toggleSolo( 2 );
    model.toggleSolo( -5 );
    SW_EXPECT_EQUAL( VFXPreviewViewModel::kNoSolo, model.getSoloEmitter() );
}

/** @brief [VFXPreviewViewModelTest] 캐릭터 타깃은 바닥 위 반지름 kTargetOrbitRadius 의 원을 돈다(트레일이 보이게 움직인다) */
SW_TEST_CASE( VFXPreviewViewModelTest, TargetOrbitStaysOnTheCircle )
{
    const float3 start = VFXPreviewViewModel::computeOrbitPosition( 0.0f );
    SW_EXPECT_NEAR( VFXPreviewViewModel::kTargetOrbitRadius, start._x, 1e-5f );
    SW_EXPECT_NEAR( 0.0f, start._z, 1e-5f );
    const float3 quarter = VFXPreviewViewModel::computeOrbitPosition( MathUtil::kHalfPi );
    SW_EXPECT_NEAR( 0.0f, quarter._x, 1e-4f );
    SW_EXPECT_NEAR( VFXPreviewViewModel::kTargetOrbitRadius, quarter._z, 1e-4f );
    for ( int32 angleIndex = 0; static_cast<float32>( angleIndex ) * 0.7f < MathUtil::kTwoPi; ++angleIndex )
    {
        const float32 angle = static_cast<float32>( angleIndex ) * 0.7f;
        const float3  point = VFXPreviewViewModel::computeOrbitPosition( angle );
        SW_EXPECT_NEAR( 0.0f, point._y, 1e-6f );
        SW_EXPECT_NEAR( VFXPreviewViewModel::kTargetOrbitRadius, MathUtil::sqrt( point._x * point._x + point._z * point._z ), 1e-4f );
    }
}

SW_TEST_FILE_END()
