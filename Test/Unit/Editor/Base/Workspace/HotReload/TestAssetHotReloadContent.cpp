// AssetHotReloadContentTest — 파일 하나를 보이는 창의 자동 갱신 판정(내용 해시 · 감시 변경 번호, nogpu, 임시 파일).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAssetHotReloadContent )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [AssetHotReloadContentTest] 처음 본 내용은 바뀐 것이고, 그대로면 아니며, 저장으로 내용이 바뀌면 다시 바뀐 것이다 — 같은 크기로 곧바로 다시 쓴 저장도(도장이 같을 수 있다).
 *        같은 내용으로 다시 쓰면 바뀐 것이 아니다. 지운 파일은 다시 읽을 것이 없다
 */
SW_TEST_CASE( AssetHotReloadContentTest, ContentHashDetectsASave )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "fire.data.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<VFXEffectDef />" ).has_value() );
    uint64 hash = 0;
    SW_EXPECT_TRUE( AssetHotReloadSubsystem::updateContentHash( path, hash ) );
    SW_EXPECT_FALSE( AssetHotReloadSubsystem::updateContentHash( path, hash ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<VFXEffectDef _note=\"saved by the catalog editor\" />" ).has_value() );
    SW_EXPECT_TRUE( AssetHotReloadSubsystem::updateContentHash( path, hash ) );
    SW_EXPECT_FALSE( AssetHotReloadSubsystem::updateContentHash( path, hash ) );

    // 같은 크기 — 같은 틱이면 (크기, 쓰기 시각) 도장이 같다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<VFXEffectDef _note=\"saved by the catalog editoR\" />" ).has_value() );
    SW_EXPECT_TRUE( AssetHotReloadSubsystem::updateContentHash( path, hash ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<VFXEffectDef _note=\"saved by the catalog editoR\" />" ).has_value() );
    SW_EXPECT_FALSE( AssetHotReloadSubsystem::updateContentHash( path, hash ) );

    // 없는 파일의 해시는 0(못 읽음)이다 — 스트림 해시(ContentHash::computeFileStream)는 크기를 조용히 물어 로그 없이 NotFound 값을 돌려준다.
    SW_EXPECT_FALSE( AssetHotReloadSubsystem::updateContentHash( test::TestRunner::makeScratchPath( "missing.data.xml" ), hash ) );
}

/** @brief [AssetHotReloadContentTest] 읽지 못한 파일은 감시 번호를 소비하지 않는다 — 소비하면 같은 저장을 다시 보지 않아 다음 변경까지 자동 갱신이 멈춘다 */
SW_TEST_CASE( AssetHotReloadContentTest, UnreadableFileKeepsTheChangeSerial )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "writing.data.xml" );
    (void)FileUtil::removeFile( path );
    uint64 seenSerial = 0;
    uint64 hash       = 0;
    SW_EXPECT_FALSE( AssetHotReloadSubsystem::pollContentChange( path, 1, seenSerial, hash ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, seenSerial );

    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<VFXEffectDef />" ).has_value() );
    SW_EXPECT_TRUE( AssetHotReloadSubsystem::pollContentChange( path, 1, seenSerial, hash ) ); // 같은 번호로 다시 본다
    SW_EXPECT_EQUAL( uint64{ 1 }, seenSerial );
    SW_EXPECT_FALSE( AssetHotReloadSubsystem::pollContentChange( path, 1, seenSerial, hash ) );
}

SW_TEST_FILE_END()
