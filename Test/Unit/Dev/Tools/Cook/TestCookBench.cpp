/**
 * @file TestCookBench.cpp
 * @brief 쿠킹의 수에 따라 느는 자리입니다 — 팩 쓰기 · 몫 나누기(파일 100 · 1 천 · 1 만), 바뀐 것 없는 쿠킹의 바닥 비용(`CookCache` 가 모두 다시 쓰는 실행), 바뀐 파일 1 % 의 패치.
 *        시간 문턱은 두지 않고 값을 로그(`CookBenchTest.*`)로 남긴다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=CookBenchTest.*` 5 번, 줄마다 중앙값. 담을 것 고르기(`PackDependencySet`)는 그 테스트의 메모리 입구를 쓰려고
 *          TestPackDependencySet.cpp 에 같은 묶음 이름으로 있다(`CookBenchTest.DependencySelectionCost`).
 *          팩 쓰기는 쿠커가 쓰는 스트림 쓰기(`PackStreamWriter`)를 테스트 도우미로 부른다 — 쿠커 전체(`PackCooker::cookAllPacks`)는 콘텐츠 트리와 게임 설정이 있어야 돌아 시나리오 쪽 몫이다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/System/Config/Pack/PackConfig.h"
#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/PackCooker.h"
#include "Dev/Tools/Cook/PackPatchBuilder.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Data/Content/Pack/PackManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Cook/CookCacheTestAccess.h"
#include "Unit/Engine/Data/Asset/Cook/DerivedDataCacheTestAccess.h"
#include "Unit/Engine/Data/Content/Pack/PackTestUtil.h"

SW_TEST_FILE_BEGIN( TestCookBench )

using namespace sw;

namespace
{
    struct CookBenchInternal
    {
        static constexpr uint32 kEntryBytes = 1024; ///< 항목 하나의 크기(작은 데이터 파일)

        static string makeEntryPath( uint32 index )
        {
            StringBuilder<constant::buffer::kMax64> path;
            path.appendFormat( "data/bench_%#.txt", index );
            return path.toString();
        }

        /** @brief 항목 @p index 의 글입니다. @p revision 이 다르면 내용이 다르다(패치가 바뀐 파일로 본다). */
        static string makeEntryText( uint32 index, uint32 revision )
        {
            StringBuilder<constant::buffer::kMax64> head;
            head.appendFormat( "%#:%#:", index, revision );
            string text = head.toString();
            text.resize( kEntryBytes, 'x' );
            return text;
        }

        /** @brief 도메인 `game` 의 팩을 항목 @p entryCount 개로 씁니다. 앞 @p changedCount 개는 @p revision 판이고 나머지는 0 판입니다. */
        static bool writeBuild( const AbsolutePath& folder, uint32 entryCount, uint32 changedCount, uint32 revision )
        {
            vector<pair<string, string>> listEntry;
            listEntry.reserve( entryCount );
            for ( uint32 index = 0; index < entryCount; ++index )
            {
                listEntry.emplace_back( makeEntryPath( index ), makeEntryText( index, index < changedCount ? revision : 0 ) );
            }
            return PackTestUtil::writeTextPack( folder.join( PackFolderLayout::findDomainFolder( "game" ) ).join( "game.pack" ), "game", listEntry );
        }

        /** @brief 항목 @p entryCount 개의 팩 쓰기와 몫 나누기 시간을 로그로 남깁니다. 팩을 썼고 나누기가 됐으면 true 입니다. */
        static bool measurePackWrite( uint32 entryCount )
        {
            StringBuilder<constant::buffer::kMax64> folderName;
            folderName.appendFormat( "PackWrite%#", entryCount );
            const AbsolutePath folder = test::TestRunner::makeScratchPath( folderName.view() );
            const Stopwatch    writeWatch;
            const bool         bWritten    = writeBuild( folder, entryCount, 0, 0 );
            const int64        writeMicros = writeWatch.getElapsed().toMicroseconds();

            vector<PackCooker::SplitEntry> listSplitEntry;
            listSplitEntry.reserve( entryCount );
            for ( uint32 index = 0; index < entryCount; ++index )
            {
                listSplitEntry.push_back( PackCooker::SplitEntry{ makeEntryPath( index ), kEntryBytes } );
            }
            PackSplitSettings split;
            split._maxPackBytes = uint64{ 1024 } * 1024; // 1 MiB — 항목 1 만 개가 열 몫쯤으로 갈린다
            const Stopwatch                          splitWatch;
            const expected<vector<PackCooker::Part>> listPart = PackCooker::splitIntoParts( listSplitEntry, split, {} );
            SW_LOG_INFO_ID( "CookBenchTest.PackWriteCost", "%# files: write %# us / split %# us (%# listPart)", entryCount, writeMicros, splitWatch.getElapsed().toMicroseconds(),
                            listPart.has_value() ? listPart->size() : size_t{ 0 } );
            return bWritten && listPart.has_value();
        }

        /**
         * @brief 출력 @p outputCount 개를 한 번 굽고, 새 저장소(다음 실행)로 다시 돌린 시간을 로그로 남깁니다 — 둘째 실행은 모두 다시 쓴다(굽지 않는다).
         * @return 첫 실행이 모두 구웠고 둘째가 하나도 굽지 않았으면 true 입니다.
         */
        static bool measureUnchangedCook( uint32 outputCount )
        {
            StringBuilder<constant::buffer::kMax64> folderName;
            folderName.appendFormat( "Unchanged%#", outputCount );
            const AbsolutePath root      = test::TestRunner::makeScratchPath( folderName.view() );
            const AbsolutePath inputPath = root.join( "Source/a.txt" );
            if ( FileUtil::writeFile( inputPath, "one" ).has_value() == false )
                return false;
            const CookJobDesc desc    = CookJobDesc::makeShader( 1, "Bench", 0 );
            const auto        makeRun = [&root]()
            {
                return CookCache{
                    root.join( "Record" ),
                    DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{ DerivedDataLayer{ root.join( "DDC" ), DerivedDataAccess::ReadWrite } }
                     )
                };
            };
            uint32     bakeCount = 0;
            const auto cookAll   = [&]( const CookCache& cookCache ) -> uint32
            {
                uint32 doneCount = 0;
                for ( uint32 index = 0; index < outputCount; ++index )
                {
                    StringBuilder<constant::buffer::kMax64> outputID;
                    outputID.appendFormat( "out_%#.bin", index );
                    const AbsolutePath outputPath = root.join( "Cooked" ).join( outputID.view() );
                    const CookResult   result     = cookCache.cookFile( desc, outputID.view(), outputPath, [&]
                    {
                        ++bakeCount;
                        vector<uint8> bytes;
                        if ( AssetIO::readBinaryFile( inputPath, bytes ) == false )
                            return CookOutputResult::Failed;
                        return FileUtil::writeFile( outputPath, outputID.view() ).has_value() ? CookOutputResult::Written : CookOutputResult::Failed;
                    } );
                    if ( result != CookResult::Failed )
                        ++doneCount;
                }
                return doneCount;
            };
            const CookCache firstRun = makeRun();
            const Stopwatch firstWatch;
            const uint32    firstDone   = cookAll( firstRun );
            const int64     firstMicros = firstWatch.getElapsed().toMicroseconds();
            const uint32    firstBakes  = bakeCount;
            const CookCache nextRun     = makeRun();
            const Stopwatch nextWatch;
            const uint32    nextDone = cookAll( nextRun );
            SW_LOG_INFO_ID( "CookBenchTest.UnchangedCookCost", "%# outputs: first cook %# us / unchanged cook %# us (reused %#)", outputCount, firstMicros, nextWatch.getElapsed().toMicroseconds(),
                            CookCacheTestAccess::getStats( nextRun )._reusedCount );
            return firstDone == outputCount && nextDone == outputCount && firstBakes == outputCount && bakeCount == firstBakes;
        }

        /** @brief 항목 @p entryCount 개 가운데 1 % 가 바뀐 두 빌드의 패치를 만드는 시간을 로그로 남깁니다. 패치가 만들어졌으면 true 입니다. */
        static bool measurePatch( uint32 entryCount )
        {
            StringBuilder<constant::buffer::kMax64> folderName;
            folderName.appendFormat( "Patch%#", entryCount );
            const AbsolutePath root         = test::TestRunner::makeScratchPath( folderName.view() );
            const AbsolutePath oldFolder    = root.join( "old" );
            const AbsolutePath newFolder    = root.join( "new" );
            const AbsolutePath recordPath   = root.join( "1.packbuild" );
            const uint32       changedCount = entryCount / 100;
            if ( writeBuild( oldFolder, entryCount, 0, 0 ) == false || writeBuild( newFolder, entryCount, changedCount, 1 ) == false )
                return false;
            const Stopwatch recordWatch;
            const bool      bRecorded    = PackPatchBuilder::writeBuildRecord( oldFolder, "1", recordPath );
            const int64     recordMicros = recordWatch.getElapsed().toMicroseconds();
            const Stopwatch patchWatch;
            const bool      bPatched = bRecorded && PackPatchBuilder::makePatch( PackPatchBuilder::BuildParams{ {}, newFolder, recordPath, string{ "2" }, root.join( "out" ), PackTestUtil::makeDesc( "" ) } );
            SW_LOG_INFO_ID( "CookBenchTest.PatchCost", "%# files, %# changed: build record %# us / patch %# us", entryCount, changedCount, recordMicros, patchWatch.getElapsed().toMicroseconds() );
            return bPatched;
        }
    };
} // namespace

/** @brief [CookBenchTest] 파일 100 · 1 천 · 1 만 개 팩의 쓰기와 몫 나누기(`PackCooker::splitIntoParts`) 비용입니다. */
SW_TEST_CASE( CookBenchTest, PackWriteCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = CookBenchInternal;
    SW_EXPECT_TRUE( Internal::measurePackWrite( 100 ) );
    SW_EXPECT_TRUE( Internal::measurePackWrite( 1000 ) );
    SW_EXPECT_TRUE( Internal::measurePackWrite( 10000 ) );
}

/** @brief [CookBenchTest] 입력이 그대로인 출력 100 · 1 천 개를 다시 돌리는 비용입니다(기록 읽기 · 입력 해시 견주기 — 굽지 않는 실행의 바닥). */
SW_TEST_CASE( CookBenchTest, UnchangedCookCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = CookBenchInternal;
    SW_EXPECT_TRUE( Internal::measureUnchangedCook( 100 ) );
    SW_EXPECT_TRUE( Internal::measureUnchangedCook( 1000 ) );
}

/** @brief [CookBenchTest] 파일 100 · 1 천 · 1 만 개 가운데 1 % 가 바뀐 빌드의 내용 목록 쓰기와 패치 만들기 비용입니다. */
SW_TEST_CASE( CookBenchTest, PatchCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = CookBenchInternal;
    SW_EXPECT_TRUE( Internal::measurePatch( 100 ) );
    SW_EXPECT_TRUE( Internal::measurePatch( 1000 ) );
    SW_EXPECT_TRUE( Internal::measurePatch( 10000 ) );
}

SW_TEST_FILE_END()
