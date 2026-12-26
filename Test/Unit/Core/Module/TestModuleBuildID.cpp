// ModuleBuildID — 실행 파일 · 이 코드가 든 모듈 · OS 라이브러리의 빌드 id 를 올라온 이미지에서 읽고, 심볼 서버 열쇠의 모양(16진)을 지키는지.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Module/HostEntry.h"
#include "Core/Module/ModuleBuildID.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"
#elif defined( SW_PLATFORM_LINUX )
    #include <gnu/libc-version.h>
#elif defined( SW_PLATFORM_ANDROID )
    #include <android/log.h>
#elif defined( SW_PLATFORM_WEB )
// wasm 모듈에는 빌드 id 가 없다 — 아래 웹 케이스 하나만 본다.
#else
    #error "Unsupported platform"
#endif

SW_TEST_FILE_BEGIN( TestModuleBuildID )

using namespace sw;

#if defined( SW_PLATFORM_WEB )
/** @brief wasm 모듈에는 ELF build-id 가 없다 — 찾기는 빈 결과다(심볼은 `-gseparate-dwarf` 파일 이름으로 찾는다). */
SW_TEST_CASE( ModuleBuildIDTest, WebModuleHasNoBuildID )
{
    SW_EXPECT_FALSE( ModuleBuildID::find( nullptr ).isValid() );
    SW_EXPECT_FALSE( ModuleBuildID::foldBuildID( {} ).has_value() ); // 리플레이는 기록을 거절한다
}
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
namespace
{
    bool isModuleBuildIDHex( string_view text )
    {
        for ( const utf8 character : text )
        {
            if ( CharUtil::isHexDigit( character ) == false )
                return false;
        }
        return text.empty() == false;
    }
} // namespace

/**
 * @brief 실행 파일의 빌드 id 는 16진 열쇠다(Windows 는 GUID 32 자리 + age, PDB 경로 포함).
 * @details 모든 구성이 서명을 적는다 — Windows 는 /DEBUG 의 PE CodeView RSDS, 리눅스는 --build-id 의 ELF 노트(cmake/Toolchain/Compiler/Clang.cmake).
 */
SW_TEST_CASE( ModuleBuildIDTest, ExecutableHasASymbolKey )
{
    const ModuleBuildID executable = ModuleBuildID::find( nullptr );
    SW_EXPECT_FALSE( executable._modulePath.empty() );
    SW_REQUIRE_TRUE_MSG( executable.isValid(), "every configuration links with a build id (Windows /DEBUG RSDS, Linux --build-id)" );
    SW_EXPECT_TRUE_MSG( isModuleBuildIDHex( executable._id ), executable._id );
    #if defined( SW_PLATFORM_WINDOWS )
    SW_EXPECT_TRUE( executable._id.size() >= 33 );
    SW_EXPECT_TRUE_MSG( StringUtil::endsWith( executable._debugFile, ".pdb", TextCase::IgnoreCase ), executable._debugFile );
        #if defined( SW_RELEASE )
    // Release 는 PDB 이름만 적는다(/PDBALTPATH:%_PDB%) — 빌드 기계의 경로가 배포물에 새지 않는다.
    SW_EXPECT_TRUE_MSG( PathUtil::getFileNamePart( executable._debugFile ) == executable._debugFile, executable._debugFile );
        #endif
    #endif
}

    #if defined( SW_PLATFORM_WINDOWS )
/**
 * @brief Windows 호스트 실행 파일은 부트스트랩이라 `find( nullptr )` 는 실행 파일이 아니라 그것이 올린 코드 이미지(`Bin/Modules/<실행 파일>Main.dll`)를 읽는다.
 * @details 크래시 보고의 심볼 열쇠 · 이 실행의 빌드 id 가 부트스트랩(코드가 거의 없어 빌드마다 같다)을 보면 호스트 코드가 바뀌어도 열쇠가 같다.
 *          단위 테스트를 싣는 호스트(App · Server · OnlineLoadBot)는 모두 부트스트랩이다(`sw_add_host_executable`). 기대 이름은 cmake 의 `<실행 파일>Main` 규칙에서 따로 짓는다.
 */
SW_TEST_CASE( ModuleBuildIDTest, ExecutableIsTheHostCodeImage )
{
    constexpr string_view kExecutableSuffix = ".exe";
    const string          executablePath    = FileUtil::getExecutablePath().str();
    const string_view     executableName    = PathUtil::getFileNamePart( executablePath );
    SW_REQUIRE_TRUE_MSG( StringUtil::endsWith( executableName, kExecutableSuffix, TextCase::IgnoreCase ), executablePath );
    const DynamicLibraryView executable = DynamicLibraryView::findLoadedAndPin( executableName ); // 실행 파일은 프로세스 끝까지 있어 고정해도 바뀌는 것이 없다
    SW_REQUIRE_TRUE_MSG( executable.findSymbol( HostEntry::kCodeImageSymbolName ) != nullptr, "the host executable is a bootstrap that exports its code image handle" );

    const ModuleBuildID host = ModuleBuildID::find( nullptr );
    SW_REQUIRE_TRUE( host.isValid() );
    SW_EXPECT_FALSE_MSG( PathUtil::isSameDiskPath( host._modulePath, executablePath ), host._modulePath );
    StringBuilder<constant::buffer::kMax256> expectedName;
    expectedName.appendFormat( "%#Main.dll", executableName.substr( 0, executableName.size() - kExecutableSuffix.size() ) );
    SW_EXPECT_TRUE_MSG( StringUtil::endsWith( host._modulePath, expectedName.view(), TextCase::IgnoreCase ), host._modulePath );
}
    #endif

/**
 * @brief 이 코드가 든 모듈 안의 두 주소는 같은 빌드 id · 경로를 준다.
 * @details Dev 는 Core 가 Engine.dll 에 들어 실행 파일과 다른 모듈이므로(옛 테스트는 실행 파일과 같다고 기대해 졌다) 같은 모듈 안 두 주소끼리 비교한다.
 */
SW_TEST_CASE( ModuleBuildIDTest, AddressesInsideOneModuleShareItsKey )
{
    const ModuleBuildID self  = ModuleBuildID::find( reinterpret_cast<const void*>( &isModuleBuildIDHex ) );
    const ModuleBuildID other = ModuleBuildID::find( reinterpret_cast<const void*>( &ModuleBuildID::find ) );
    SW_REQUIRE_TRUE( self.isValid() );
    SW_EXPECT_TRUE_MSG( isModuleBuildIDHex( self._id ), self._id );
    SW_EXPECT_EQUAL( self._id, other._id );
    SW_EXPECT_TRUE( PathUtil::isSameDiskPath( self._modulePath, other._modulePath ) );
}

/**
 * @brief 다른 모듈(OS 라이브러리)의 주소는 그 모듈의 빌드 id 를 준다.
 */
SW_TEST_CASE( ModuleBuildIDTest, AddressInsideAnotherModuleNamesThatModule )
{
    const ModuleBuildID executable = ModuleBuildID::find( nullptr );
    #if defined( SW_PLATFORM_WINDOWS )
    const ModuleBuildID system = ModuleBuildID::find( reinterpret_cast<const void*>( &GetTickCount64 ) );
    SW_REQUIRE_TRUE( system.isValid() );
    SW_EXPECT_TRUE( system._id != executable._id );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( system._modulePath, ".dll", TextCase::IgnoreCase ), system._modulePath );
    #elif defined( SW_PLATFORM_LINUX )
    // libc 함수 중 새니타이저가 가로채지 않는 것을 고른다 — ASan · TSan 은 fflush · malloc 같은 함수를 실행 파일에 정적으로 든 런타임에서
    // 가로채므로, 그 주소는 libc 가 아니라 실행 파일 안이다.
    const ModuleBuildID system = ModuleBuildID::find( reinterpret_cast<const void*>( &gnu_get_libc_version ) );
    SW_EXPECT_FALSE( system._modulePath.empty() );
    SW_EXPECT_FALSE( PathUtil::isSameDiskPath( system._modulePath, executable._modulePath ) );
    #elif defined( SW_PLATFORM_ANDROID )
    const ModuleBuildID system = ModuleBuildID::find( reinterpret_cast<const void*>( &__android_log_print ) );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( system._modulePath, "liblog", TextCase::IgnoreCase ), system._modulePath );
    SW_EXPECT_FALSE( PathUtil::isSameDiskPath( system._modulePath, executable._modulePath ) );
    #else
        #error "Unsupported platform"
    #endif
}

/**
 * @brief 이 실행의 빌드 id 는 주소를 받은 차례와 상관없고, 이미 센 이미지(실행 파일 · 엔진)는 값을 바꾸지 않으며, 다른 이미지를 더하면 바뀌고,
 *        빌드 id 없는 주소가 하나라도 있으면 비어 있다.
 */
SW_TEST_CASE( ModuleBuildIDTest, FoldCountsEachImageOnceInKeyOrder )
{
    #if defined( SW_PLATFORM_WINDOWS )
    const void* const pSystemImage = reinterpret_cast<const void*>( &GetTickCount64 );
    #elif defined( SW_PLATFORM_LINUX )
    const void* const pSystemImage = reinterpret_cast<const void*>( &gnu_get_libc_version );
    #elif defined( SW_PLATFORM_ANDROID )
    const void* const pSystemImage = reinterpret_cast<const void*>( &__android_log_print );
    #else
        #error "Unsupported platform"
    #endif
    const void* const      pTestImage   = reinterpret_cast<const void*>( &isModuleBuildIDHex );
    const void* const      pEngineImage = reinterpret_cast<const void*>( &ModuleBuildID::find );
    const optional<uint64> hostOnly     = ModuleBuildID::foldBuildID( {} );
    SW_REQUIRE_TRUE( hostOnly.has_value() );
    // 테스트 함수는 실행 파일이나 엔진 이미지 안에 있다. 둘 다 이미 센 이미지다.
    const optional<uint64> counted = ModuleBuildID::foldBuildID( { pTestImage, pEngineImage, pTestImage } );
    SW_REQUIRE_TRUE( counted.has_value() );
    SW_EXPECT_EQUAL( *counted, *hostOnly );

    const optional<uint64> systemFirst = ModuleBuildID::foldBuildID( { pSystemImage, pTestImage } );
    const optional<uint64> systemLast  = ModuleBuildID::foldBuildID( { pTestImage, pSystemImage } );
    if ( ModuleBuildID::find( pSystemImage ).isValid() ) // 리눅스 배포판의 libc 가 build-id 노트 없이 링크됐을 수 있다
    {
        SW_REQUIRE_TRUE( systemFirst.has_value() && systemLast.has_value() );
        SW_EXPECT_EQUAL( *systemFirst, *systemLast );
        SW_EXPECT_TRUE( *systemFirst != *hostOnly );
        // 열쇠를 이미 아는 쪽(모듈 등록 호스트)이 접은 값도 같다.
        const optional<uint64> fromKeys = ModuleBuildID::foldImageKeys( { ModuleBuildID::find( pSystemImage )._id } );
        SW_REQUIRE_TRUE( fromKeys.has_value() );
        SW_EXPECT_EQUAL( *systemFirst, *fromKeys );
    }
    else
    {
        SW_EXPECT_FALSE( systemFirst.has_value() );
    }

    const vector<uint8> heapBytes( 16, 0 ); // 힙 주소는 어느 이미지에도 없다
    SW_EXPECT_FALSE( ModuleBuildID::foldBuildID( { heapBytes.data() } ).has_value() );
}

#else
    #error "Unsupported platform"
#endif
SW_TEST_FILE_END()
