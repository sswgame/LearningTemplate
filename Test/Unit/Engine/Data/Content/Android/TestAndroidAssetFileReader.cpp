// AndroidAssetFileReader(Android) — 앱이 기동할 때 넘긴 묶음 소스로 APK 안의 팩을 나열하고 구간으로 읽는다. 경로 옮기기 · 가짜 묶음은 TestBundledContentFileSource 가 데스크톱에서 본다.
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/File/ByteRange.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAndroidAssetFileReader )

using namespace sw;

/** @brief [AndroidAssetFileReaderTest] APK 의 팩은 압축 없이 들어 있어 파일 기준 위치로 읽히고, 파일 끝을 넘는 구간과 없는 이름은 진다 */
SW_TEST_CASE( AndroidAssetFileReaderTest, PacksInTheAPKAreListedAndReadByRange )
{
    const IContentFileSource& source      = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getFileSource();
    const AbsolutePath&       packsFolder = ProcessRoots::get()._packs;
    vector<DiskPath>          listPack;
    SW_REQUIRE_TRUE( source.collectFiles( packsFolder, listPack ) );
    SW_REQUIRE_FALSE( listPack.empty() );

    const AsyncFileHandle file = source.open( listPack[0] );
    SW_REQUIRE_TRUE( file.isValid() );
    constexpr uint64 kProbeSize = 16;
    SW_REQUIRE_TRUE( file.getSize() > kProbeSize );
    vector<uint8> direct( static_cast<size_t>( kProbeSize ), 0 );
    vector<uint8> ranged;
    SW_REQUIRE_TRUE( file.readAt( 0, direct.data(), direct.size() ) );
    SW_REQUIRE_TRUE( source.readFile( listPack[0], ByteRange{ 0, kProbeSize }, ranged ) );
    SW_EXPECT_TRUE( direct == ranged );
    SW_REQUIRE_TRUE( file.readAt( file.getSize() - kProbeSize, direct.data(), direct.size() ) ); // 마지막 바이트까지 닿는다
    SW_EXPECT_FALSE( file.readAt( file.getSize() - 1, direct.data(), direct.size() ) );          // APK 에 바이트가 더 있어도 이 파일의 끝에서 진다

    SW_EXPECT_FALSE( source.open( packsFolder.join( "sw_no_such_file.pack" ) ).isValid() );
}

SW_TEST_FILE_END()
