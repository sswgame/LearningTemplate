// AssetWriterTest — 에디터가 파일을 쓰는 문 하나: 읽기 전용 · 밖에서 바뀐 파일 · 없는 폴더 · 여러 파일 저장 · 되돌리기 쓰기(nogpu). 읽기 전용은 버전 관리가 잠그지 않은 파일(git LFS lockable)이다.
#include "pch.h"

#include "Core/Container/span.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Asset/AssetWriter.h"

#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedPlatformFiles.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestAssetWriter )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct AssetFileExpectationTestAccess @brief `AssetWriter::FileExpectation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetFileExpectationTestAccess
    {
        static constexpr const utf8* kFileRequiredField = "_bFileRequired";

        static AssetWriter::FileExpectation absent()
        {
            AssetWriter::FileExpectation expectation = AssetWriter::FileExpectation::existingText( string_view{} );
            test::ReflectedFieldRead::write<bool>( expectation, kFileRequiredField, false );
            return expectation;
        }
    };

    string readText( const DiskPath& path )
    {
        string text;
        SW_EXPECT_TRUE( FileUtil::readTextFile( path, text ).has_value() );
        return text;
    }

    /** @brief `saveToFile` 만 있는 에셋 흉내입니다. 쓸지 정한다. */
    struct FakeAsset
    {
        bool _bWrites{ true };

        bool saveToFile( const AbsolutePath& path ) const { return _bWrites && FileUtil::writeFile( path, "asset" ).has_value(); }
    };

    /** @brief `FileUtil::writeFile( TPath, 글 )` 이 컴파일되면 참입니다(오버로드가 여럿이라 함수 주소 대신 호출 식으로 본다). */
    template <typename TPath, typename = void>
    struct CanWriteFile : std::false_type
    {
    };
    template <typename TPath>
    struct CanWriteFile<TPath, std::void_t<decltype( FileUtil::writeFile( std::declval<TPath>(), string_view{} ) )>> : std::true_type
    {
    };

    /** @brief `FileUtil::removeFile( TPath )` 가 컴파일되면 참입니다(경로 판과 `FileWriteTarget` 판 두 오버로드라 호출 식으로 본다). */
    template <typename TPath, typename = void>
    struct CanRemoveFile : std::false_type
    {
    };
    template <typename TPath>
    struct CanRemoveFile<TPath, std::void_t<decltype( FileUtil::removeFile( std::declval<TPath>() ) )>> : std::true_type
    {
    };
} // namespace

// 에셋 id 를 푼 경로는 쓰는 함수에 들어가지 않는다 — 문을 지나지 않은 쓰기가 컴파일되지 않는다.
static_assert( std::is_convertible_v<DiskPath, AbsolutePath> == false, "a content path must not turn into a writable path" );
static_assert( CanWriteFile<const AbsolutePath&>::value, "the check below must see the real write entry" );
static_assert( CanWriteFile<const DiskPath&>::value == false, "FileUtil must not write a content path" );
static_assert( CanRemoveFile<const AbsolutePath&>::value, "the check below must see the real remove entry" );
static_assert( CanRemoveFile<const DiskPath&>::value == false, "FileUtil must not remove a content path" );

/** @brief [AssetWriterTest] 읽기 전용 파일은 쓰기 앞에서 거절하고(알림 · 경고) 파일 내용 · 속성은 그대로다. 쓰기를 다시 허락하면 쓴다 */
SW_TEST_CASE( AssetWriterTest, ReadOnlyFileIsRefusedAndKept )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              path = domain.makeDiskPath( "locked.material" );
    AssetWriter                     writer{ AssetWriteBaseline::Captured };
    SW_REQUIRE_TRUE( writer.writeText( path, "kept" ) == AssetWriteResult::Written );
    SW_REQUIRE_TRUE( FileUtil::setWritable( path, false ).has_value() );

    SW_EXPECT_LOG( "AssetWriter.ReadOnly" );
    SW_EXPECT_TRUE( AssetWriter::warnIfReadOnly( path, SW_LOCKEYREF( "EdCommon", "SaveRefusedTitle" ) ) );
    SW_EXPECT_TRUE( writer.writeText( path, "overwritten" ) == AssetWriteResult::Refused );
    SW_EXPECT_TRUE( FileUtil::isReadOnlyFile( path ) );
    SW_EXPECT_EQUAL( readText( path ), string( "kept" ) );

    SW_REQUIRE_TRUE( FileUtil::setWritable( path, true ).has_value() ); // 케이스 폴더 정리가 Windows 에서 읽기 전용 파일을 지우지 못한다
    SW_EXPECT_FALSE( AssetWriter::warnIfReadOnly( path, SW_LOCKEYREF( "EdCommon", "SaveRefusedTitle" ) ) );
    SW_EXPECT_TRUE( writer.writeText( path, "overwritten" ) == AssetWriteResult::Written );
}

/** @brief [AssetWriterTest] 지금 플랫폼의 전용 파일이 덮은 기본 파일은 저장을 거절한다 — 편집기가 연 전용 내용이 다른 플랫폼의 기본 파일을 덮지 않는다. 전용 파일 자신은 쓴다 */
SW_TEST_CASE( AssetWriterTest, BaseHiddenByAPlatformFileIsRefused )
{
    const test::ScopedPlatformFiles files;
    AssetWriter                     writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_LOG( "AssetWriter.HiddenByPlatformFile" );
    SW_EXPECT_TRUE( writer.writeText( files.getBasePath(), "overwritten" ) == AssetWriteResult::Refused );
    SW_EXPECT_EQUAL( readText( files.getBasePath() ), string( "base" ) );
    SW_EXPECT_TRUE( writer.writeText( files.getPlatformPath(), "edited" ) == AssetWriteResult::Written );
}

/** @brief [AssetWriterTest] 폴더는 그 아래 모든 파일을 본다 — 깊은 곳의 읽기 전용 파일 하나가 폴더 전체를 막는다. 없는 자리(새로 만들 파일)는 막지 않는다 */
SW_TEST_CASE( AssetWriterTest, FolderIsRefusedByAReadOnlyFileUnderIt )
{
    const AbsolutePath folder     = test::TestRunner::makeScratchPath( "pack" );
    const AbsolutePath writable   = folder.join( "a.material" );
    const AbsolutePath readOnly   = folder.join( "deep/b.material" );
    const AbsolutePath missingNew = folder.join( "new.material" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( writable, "a" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( readOnly, "b" ).has_value() );
    SW_EXPECT_FALSE( AssetWriter::findReadOnlyAtOrUnder( folder ).has_value() );

    SW_REQUIRE_TRUE( FileUtil::setWritable( readOnly, false ).has_value() );
    const optional<string> found = AssetWriter::findReadOnlyAtOrUnder( folder );
    SW_REQUIRE_TRUE( found.has_value() );
    SW_EXPECT_EQUAL( *found, PathUtil::normalizeSeparators( readOnly.str() ) );
    SW_EXPECT_FALSE( AssetWriter::findReadOnlyAtOrUnder( writable ).has_value() );
    SW_EXPECT_FALSE( AssetWriter::findReadOnlyAtOrUnder( missingNew ).has_value() );

    SW_REQUIRE_TRUE( FileUtil::setWritable( readOnly, true ).has_value() );
}

/** @brief [AssetWriterTest] 엔진 객체가 읽은 때의 해시를 기준으로 적으면 그 뒤 바깥 변경을 막고, 같은 해시를 다시 적어도 거절한 기억이 남아 다음 저장이 덮는다 */
SW_TEST_CASE( AssetWriterTest, LoadedHashBaselineKeepsTheRefusal )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              path = domain.makeDiskPath( "loaded.bin" );
    const vector<uint8>             loaded{ 1, 2, 3 };
    const uint64                    loadedHash = ContentHash::computeBytesHash( loaded );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "changed outside" ).has_value() );

    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    writer.captureLoaded( path, loadedHash );
    SW_EXPECT_TRUE( writer.writeText( path, "mine" ) == AssetWriteResult::Refused );
    SW_EXPECT_EQUAL( readText( path ), string( "changed outside" ) );
    writer.captureLoaded( path, loadedHash );
    SW_EXPECT_TRUE( writer.writeText( path, "mine" ) == AssetWriteResult::Written );
}

/** @brief [AssetWriterTest] 기준이 없거나 같은 파일은 막지 않고, 밖에서 바뀐 파일은 한 번 막는다. 알린 내용이 또 바뀌면 다시 막는다 */
SW_TEST_CASE( AssetWriterTest, OutsideChangeIsRefusedOncePerContent )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              path      = domain.makeDiskPath( "doc.xml" );
    const DiskPath                  arrPath[] = { path };
    AssetWriter                     writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_TRUE( writer.validateSave( arrPath ) ); // 아직 없는 새 자리

    string text;
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "opened" ).has_value() );
    SW_REQUIRE_TRUE( writer.readText( path, text ) );
    SW_EXPECT_TRUE( writer.validateSave( arrPath ) );
    SW_EXPECT_FALSE( writer.isChangedOnDisk( path ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "changed outside" ).has_value() );
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_TRUE( writer.isChangedOnDisk( path ) );
    SW_EXPECT_TRUE( writer.writeText( path, "mine" ) == AssetWriteResult::Refused );
    SW_EXPECT_EQUAL( readText( path ), string( "changed outside" ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "changed outside once more" ).has_value() );
    SW_EXPECT_TRUE( writer.writeText( path, "mine" ) == AssetWriteResult::Refused );
    SW_EXPECT_TRUE( writer.writeText( path, "mine" ) == AssetWriteResult::Written ); // 알고 다시 저장한다
    SW_EXPECT_EQUAL( readText( path ), string( "mine" ) );
    SW_EXPECT_TRUE( writer.writeText( path, "mine again" ) == AssetWriteResult::Written ); // 쓴 내용이 새 기준이다

    SW_REQUIRE_TRUE( FileUtil::removeFile( path ).has_value() );
    SW_EXPECT_TRUE( writer.validateSave( arrPath ) ); // 지워진 파일은 다시 만든다
}

/**
 * @brief [AssetWriterTest] 읽기 앞에 잰 기준은 읽는 사이의 바깥 쓰기를 드러낸다 — 첫 저장이 그 쓰기를 덮지 않고 알린다
 * @details 결함: 읽은 뒤에 디스크를 재어 그 사이의 바깥 쓰기가 기준에 들었고, 저장이 알리지 않고 덮었다.
 */
SW_TEST_CASE( AssetWriterTest, AWriteBetweenBaselineAndReadIsNotOverwritten )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              path = domain.makeDiskPath( "doc.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "read" ).has_value() );
    const AssetReadBaseline baseline{ path };
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "outside" ).has_value() );

    AssetWriter writer{ AssetWriteBaseline::Captured };
    writer.acceptRead( baseline );
    SW_EXPECT_TRUE( writer.isChangedOnDisk( path ) );
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_TRUE( writer.writeText( path, "mine" ) == AssetWriteResult::Refused );
    SW_EXPECT_EQUAL( readText( path ), string( "outside" ) );

    AssetWriter nextInstance{ AssetWriteBaseline::Captured }; // 에디터 모듈 리로드가 맡긴 기준도 같은 답을 낸다
    nextInstance.acceptRead( AssetReadBaseline{ path, writer.getBaselineHash( path ) } );
    SW_EXPECT_TRUE( nextInstance.isChangedOnDisk( path ) );
}

/**
 * @brief [AssetWriterTest] 글 · 바이트 쓰기는 쓴 바이트의 해시를 기준으로 적는다. 그 값이 디스크 내용의 해시와 같아야 다음 저장이 밖에서 바뀐 것으로 거절되지 않는다
 * @details 빈 글 · 줄바꿈 · BOM 처럼 쓰기 길이 바이트를 바꿀 수 있는 글을 함께 본다.
 */
SW_TEST_CASE( AssetWriterTest, WrittenBytesBecomeTheDiskBaseline )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              textPath  = domain.makeDiskPath( "doc.xml" );
    const AbsolutePath              bytesPath = domain.makeDiskPath( "doc.bin" );
    AssetWriter                     writer{ AssetWriteBaseline::Captured };
    for ( const string_view text : { string_view{ "\xEF\xBB\xBFline\r\nnext\n" }, string_view{} } )
    {
        SW_REQUIRE_TRUE( writer.writeText( textPath, text ) == AssetWriteResult::Written );
        SW_EXPECT_FALSE( writer.isChangedOnDisk( textPath ) );
    }
    const uint8 arrByte[] = { 0, 10, 13, 255 };
    SW_REQUIRE_TRUE( writer.writeBytes( bytesPath, span<const uint8>( arrByte, sizeof( arrByte ) ) ) == AssetWriteResult::Written );
    SW_EXPECT_FALSE( writer.isChangedOnDisk( bytesPath ) );
    SW_EXPECT_TRUE( writer.writeBytes( bytesPath, span<const uint8>( arrByte, sizeof( arrByte ) ) ) == AssetWriteResult::Written );
}

/** @brief [AssetWriterTest] 부모 폴더가 없으면 만들고, 쓰기가 지면 Failed 이고 기준은 그대로다(다음 저장이 밖에서 바뀐 것으로 보지 않는다) */
SW_TEST_CASE( AssetWriterTest, MissingFolderIsMadeAndAFailedSaveKeepsTheBaseline )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              path      = domain.makeDiskPath( "deep/new/asset.xml" );
    const DiskPath                  arrPath[] = { path };
    AssetWriter                     writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_TRUE( writer.saveAsset( path, FakeAsset{} ) == AssetWriteResult::Written );
    SW_EXPECT_EQUAL( readText( path ), string( "asset" ) );

    SW_EXPECT_TRUE( writer.saveAsset( path, FakeAsset{ false } ) == AssetWriteResult::Failed );
    SW_EXPECT_EQUAL( readText( path ), string( "asset" ) );
    SW_EXPECT_TRUE( writer.validateSave( arrPath ) );
    SW_EXPECT_TRUE( writer.writeText( path, "next" ) == AssetWriteResult::Written );
}

/** @brief [AssetWriterTest] 여러 파일 저장은 첫 파일을 쓰기 전에 모두 본다 — 하나라도 바뀌었으면 아무것도 쓰지 않고, 바뀐 파일을 한 번에 알려 다시 저장 한 번이면 모두 쓴다 */
SW_TEST_CASE( AssetWriterTest, EveryFileIsCheckedBeforeTheFirstWrite )
{
    const test::ScopedScratchDomain domain;
    const DiskPath                  arrPath[] = { domain.makeDiskPath( "a.xml" ), domain.makeDiskPath( "b.xml" ), domain.makeDiskPath( "c.xml" ) };
    AssetWriter                     writer{ AssetWriteBaseline::Captured };
    for ( const DiskPath& path : arrPath )
    {
        SW_REQUIRE_TRUE( writer.writeText( path, "opened" ) == AssetWriteResult::Written );
    }
    SW_EXPECT_TRUE( writer.validateSave( arrPath ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "a.xml" ), "outside" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "c.xml" ), "outside" ).has_value() );
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_FALSE( writer.validateSave( arrPath ) );
    SW_EXPECT_TRUE( writer.validateSave( arrPath ) );
    for ( const DiskPath& path : arrPath )
    {
        SW_EXPECT_TRUE( writer.writeText( path, "saved" ) == AssetWriteResult::Written );
    }
}

/** @brief [AssetWriterTest] 되돌리기 쓰기는 자기가 쓴 글만 바꾼다 — 그 사이 밖에서 바뀐 파일은 알리고 남긴다 */
SW_TEST_CASE( AssetWriterTest, UndoWriteReplacesOnlyTheTextItWrote )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              path = domain.makeDiskPath( "rig.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "after" ).has_value() );
    SW_EXPECT_TRUE( AssetWriter::replaceText( path, AssetWriter::FileExpectation::existingText( "after" ), "before" ) == AssetWriteResult::Written ); // 되돌리기
    SW_EXPECT_EQUAL( readText( path ), string( "before" ) );
    SW_EXPECT_TRUE( AssetWriter::replaceText( path, AssetWriter::FileExpectation::existingText( "before" ), "after" ) == AssetWriteResult::Written ); // 다시 하기

    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "edited outside" ).has_value() );
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_TRUE( AssetWriter::replaceText( path, AssetWriter::FileExpectation::existingText( "after" ), "before" ) == AssetWriteResult::Refused );
    SW_EXPECT_EQUAL( readText( path ), string( "edited outside" ) );
}

/** @brief [AssetWriterTest] BOM 을 떼고 읽은 글을 기대해도 BOM 있는 그 파일을 바꾼다 — 글이 다르면 BOM 이 있어도 거절한다 */
SW_TEST_CASE( AssetWriterTest, ReplaceTextIgnoresTheByteOrderMark )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              path = domain.makeDiskPath( "bom.meta" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "\xEF\xBB\xBFopened" ).has_value() );
    SW_EXPECT_TRUE( AssetWriter::replaceText( path, AssetWriter::FileExpectation::existingText( readText( path ) ), "saved" ) == AssetWriteResult::Written );
    SW_EXPECT_EQUAL( readText( path ), string( "saved" ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "\xEF\xBB\xBFoutside" ).has_value() );
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_TRUE( AssetWriter::replaceText( path, AssetWriter::FileExpectation::existingText( "saved" ), "again" ) == AssetWriteResult::Refused );
    SW_EXPECT_EQUAL( readText( path ), string( "outside" ) );
}

/** @brief [AssetWriterTest] 기대한 파일이 없으면(옮겼거나 지웠다) 되돌리기가 옛 자리에 되살리지 않는다 — 되살리면 같은 GUID 가 두 벌이다. 없던 자리 기대는 있는 파일을 덮지 않는다 */
SW_TEST_CASE( AssetWriterTest, UndoWriteDoesNotRecreateAGoneFile )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              path = domain.makeDiskPath( "moved.prefab.xml" );
    SW_EXPECT_LOG( "AssetWriter.UndoTargetMismatch" );
    SW_EXPECT_TRUE( AssetWriter::replaceText( path, AssetWriter::FileExpectation::existingText( "after" ), "before" ) == AssetWriteResult::Refused );
    SW_EXPECT_FALSE( FileUtil::exists( path ) );

    SW_EXPECT_TRUE( AssetWriter::replaceText( path, AssetFileExpectationTestAccess::absent(), "created" ) == AssetWriteResult::Written );
    SW_EXPECT_TRUE( AssetWriter::replaceText( path, AssetFileExpectationTestAccess::absent(), "again" ) == AssetWriteResult::Refused );
    SW_EXPECT_EQUAL( readText( path ), string( "created" ) );
}

/**
 * @brief [AssetWriterTest] 거절(밖에서 바뀜)은 Refused 이고 문이 남긴 경고 하나뿐이다 — 부르는 자리는 Failed 에서만 오류를 남긴다
 * @details 케이스가 선언하지 않은 Error 로그는 실패다. 거절에 오류를 더 찍던 자리(설정 페이지 저장)를 `ProjectSettingsPageTest.FirstSaveRefusesAFileChangedOnDisk` 가 같은 길로 본다.
 */
SW_TEST_CASE( AssetWriterTest, RefusalIsNotAWriteFailure )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              path = domain.makeDiskPath( "doc.json" );
    AssetWriter                     writer{ AssetWriteBaseline::Captured };
    SW_REQUIRE_TRUE( writer.writeText( path, "opened" ) == AssetWriteResult::Written );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "outside" ).has_value() );

    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    const AssetWriteResult refused = writer.saveAsset( path, FakeAsset{} );
    SW_EXPECT_TRUE( refused == AssetWriteResult::Refused );
    SW_EXPECT_EQUAL( readText( path ), string( "outside" ) );
    SW_EXPECT_TRUE( writer.saveAsset( path, FakeAsset{ false } ) == AssetWriteResult::Failed ); // 확인은 지났고 쓰기가 졌다
    SW_EXPECT_EQUAL( readText( path ), string( "outside" ) );
}

SW_TEST_FILE_END()
