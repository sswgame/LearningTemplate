#include "pch.h"

#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestReserveUniquePath )

using namespace sw;

SW_TEST_CASE( ReserveUniquePathTest, FilesTakeTheNextFreeSuffix )
{
    const AbsolutePath base = test::TestRunner::makeScratchPath( "shot" );
    for ( const utf8* pSuffix : { "", "-2", "-3" } )
    {
        StringBuilder<constant::buffer::kMax1024> expectedPath;
        expectedPath.appendFormat( "%#%#.png", base.str(), pSuffix );
        SW_EXPECT_EQUAL( expectedPath.toString(), FileUtil::reserveUniquePath( base, ".png", FileEntryType::File ).str() );
    }
    StringBuilder<constant::buffer::kMax1024> secondPath;
    secondPath.appendFormat( "%#-2.png", base.str() );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( FileUtil::toDiskPath( secondPath.view() ) ) );
}

SW_TEST_CASE( ReserveUniquePathTest, DirectoriesTakeTheNextFreeSuffix )
{
    const AbsolutePath base = test::TestRunner::makeScratchPath( "report" );
    SW_EXPECT_EQUAL( base.str(), FileUtil::reserveUniquePath( base, {}, FileEntryType::Folder ).str() );
    StringBuilder<constant::buffer::kMax1024> secondPath;
    secondPath.appendFormat( "%#-2", base.str() );
    SW_EXPECT_EQUAL( secondPath.toString(), FileUtil::reserveUniquePath( base, {}, FileEntryType::Folder ).str() );
    SW_EXPECT_TRUE( FileUtil::isFolder( FileUtil::toDiskPath( secondPath.view() ) ) );
}

// 여러 스레드가 같은 이름을 동시에 잡아도 만들기가 배타적이라 받은 이름이 모두 다르다.
SW_TEST_CASE( ReserveUniquePathTest, ConcurrentCallersNeverGetTheSameName )
{
    constexpr int32        kThreadCount = 8;
    constexpr int32        kCallCount   = 5; // 이름마다 1 번부터 다시 만들어 보므로 시도는 이름 수의 제곱이다
    const AbsolutePath     base         = test::TestRunner::makeScratchPath( "race" );
    vector<vector<string>> listPerThread( kThreadCount ); // 스레드마다 제 칸에만 쓴다
    {
        vector<thread> listThread;
        for ( int32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
        {
            listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&base, &listPerThread, threadIndex]
            {
                for ( int32 call = 0; call < kCallCount; ++call )
                {
                    listPerThread[threadIndex].push_back( FileUtil::reserveUniquePath( base, ".txt", FileEntryType::File ).str() );
                }
            } );
        }
    }
    vector<string> listName;
    for ( const vector<string>& listOfThread : listPerThread )
    {
        listName.insert( listName.end(), listOfThread.begin(), listOfThread.end() );
    }
    SW_REQUIRE_EQUAL( static_cast<size_t>( kThreadCount * kCallCount ), listName.size() );
    bool bAllDistinct = true;
    for ( size_t index = 0; index < listName.size(); ++index )
    {
        bAllDistinct = bAllDistinct && listName[index].empty() == false;
        for ( size_t other = index + 1; other < listName.size(); ++other )
        {
            bAllDistinct = bAllDistinct && listName[index] != listName[other];
        }
    }
    SW_EXPECT_TRUE( bAllDistinct );
}

SW_TEST_CASE( ReserveUniquePathTest, GivesUpAfterTheLastAttempt )
{
    const AbsolutePath base = test::TestRunner::makeScratchPath( "full" );
    SW_REQUIRE_EQUAL( base.str(), FileUtil::reserveUniquePath( base, {}, FileEntryType::Folder, 1 ).str() );
    SW_EXPECT_LOG( "File.CreateFailed" );
    SW_EXPECT_TRUE( FileUtil::reserveUniquePath( base, {}, FileEntryType::Folder, 1 ).empty() );
}

SW_TEST_FILE_END()
