// ControlGroup — `/proc/self/cgroup` 줄로 그룹을 고르고 한도 파일을 위로 올라가며 읽는 판정(가짜 파일로 Windows 에서도 돈다).
#include "pch.h"

#include "Core/Process/Process.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Core/Process/ProcessTestAccess.h"

SW_TEST_FILE_BEGIN( TestControlGroup )

using namespace sw;

namespace
{
    struct FakeKernelFile
    {
        string _path;
        string _text;
    };

    /** @brief 경로 → 글 표로 파일을 흉내 내고, 물은 경로를 차례로 적습니다. */
    struct FakeKernelFiles
    {
        vector<FakeKernelFile> _listFile;
        vector<string>         _listAsked;

        ProcessTestAccess::ReadFileDelegate makeReader()
        {
            return [this]( string_view path, string& outText )
            {
                _listAsked.push_back( string( path ) );
                for ( const FakeKernelFile& file : _listFile )
                {
                    if ( file._path == path )
                    {
                        outText = file._text;
                        return ReadResult::Read;
                    }
                }
                return ReadResult::Missing;
            };
        }
    };
} // namespace

/**
 * @brief [ControlGroupTest] v2 는 제 그룹부터 뿌리까지 `memory.max` 를 읽어 가장 작은 값을 고르고, `max` 는 한도 없음이다
 * @details 부모 그룹 한도도 이 프로세스에 걸린다. 제 그룹이 `max` 여도 부모의 1 GB 가 한도다.
 */
SW_TEST_CASE( ControlGroupTest, MemoryVersionTwoTakesSmallestUpward )
{
    FakeKernelFiles files;
    files._listFile = { { "/sys/fs/cgroup/user.slice/app.scope/memory.max", "max\n" }, { "/sys/fs/cgroup/user.slice/memory.max", "1073741824\n" } };
    const optional<uint64> bytes = ProcessTestAccess::findControlGroupMemoryLimit( "0::/user.slice/app.scope\n", files.makeReader() );
    SW_EXPECT_TRUE( bytes.has_value() && *bytes == uint64{ 1073741824 } );
    SW_EXPECT_EQUAL( size_t{ 3 }, files._listAsked.size() ); // 제 그룹 · 부모 · 마운트 뿌리
    SW_EXPECT_EQUAL( string( "/sys/fs/cgroup/memory.max" ), files._listAsked.back() );
}

/**
 * @brief [ControlGroupTest] v1 memory 줄은 v2 줄보다 앞서고, 도커 v1 처럼 그룹 폴더가 없으면 마운트 뿌리의 한도를 읽는다
 * @details 두 판이 섞인 구성(systemd hybrid)은 `0::` 줄이 함께 있어도 memory 컨트롤러가 v1 에 붙어 있다. 쉼표로 묶인 컨트롤러 목록도 가른다.
 */
SW_TEST_CASE( ControlGroupTest, MemoryVersionOneLineWinsAndFallsToMountRoot )
{
    FakeKernelFiles files;
    files._listFile = { { "/sys/fs/cgroup/memory/memory.limit_in_bytes", "536870912\n" } };
    const optional<uint64> bytes = ProcessTestAccess::findControlGroupMemoryLimit( "0::/docker/abc\n7:cpu,cpuacct:/docker/abc\n4:blkio,memory:/docker/abc\n", files.makeReader() );
    SW_EXPECT_TRUE( bytes.has_value() && *bytes == uint64{ 536870912 } );
    SW_EXPECT_EQUAL( string( "/sys/fs/cgroup/memory/docker/abc/memory.limit_in_bytes" ), files._listAsked.front() );
}

/** @brief [ControlGroupTest] memory 그룹 줄이 없거나 한도 파일을 하나도 못 읽으면 한도 없음이다 */
SW_TEST_CASE( ControlGroupTest, MemoryNoGroupOrNoFileMeansNoLimit )
{
    FakeKernelFiles files;
    SW_EXPECT_FALSE( ProcessTestAccess::findControlGroupMemoryLimit( "4:cpuset:/a\nbroken line\n", files.makeReader() ).has_value() );
    SW_EXPECT_TRUE( files._listAsked.empty() );
    SW_EXPECT_FALSE( ProcessTestAccess::findControlGroupMemoryLimit( "", files.makeReader() ).has_value() );
    SW_EXPECT_FALSE( ProcessTestAccess::findControlGroupMemoryLimit( "0::/\n", files.makeReader() ).has_value() );
    SW_EXPECT_EQUAL( size_t{ 1 }, files._listAsked.size() ); // `/` 그룹은 마운트 뿌리 하나다
}

/**
 * @brief [ControlGroupTest] v2 `cpu.max` 의 몫 / 주기를 올림한다(도커 `--cpus=1.5` 는 2, `--cpus=0.1` 은 1). `max` 는 제한 없음이다
 */
SW_TEST_CASE( ControlGroupTest, ProcessorVersionTwoRoundsQuotaUp )
{
    const auto findWith = []( string_view cpuMax )
    {
        FakeKernelFiles files;
        files._listFile = { { "/sys/fs/cgroup/app/cpu.max", string( cpuMax ) } };
        return ProcessTestAccess::findControlGroupProcessorLimit( "0::/app\n", files.makeReader() );
    };
    const optional<uint32> two = findWith( "200000 100000\n" );
    SW_EXPECT_TRUE( two.has_value() && *two == 2u );
    const optional<uint32> oneAndHalf = findWith( "150000 100000\n" );
    SW_EXPECT_TRUE( oneAndHalf.has_value() && *oneAndHalf == 2u );
    const optional<uint32> tenth = findWith( "10000 100000\n" );
    SW_EXPECT_TRUE( tenth.has_value() && *tenth == 1u );
    SW_EXPECT_FALSE( findWith( "max 100000\n" ).has_value() );
    SW_EXPECT_FALSE( findWith( "100000 0\n" ).has_value() ); // 주기 0 은 깨진 값이라 건너뛴다
}

/** @brief [ControlGroupTest] 부모 그룹의 몫이 더 작으면 그것이 한도다(제 그룹이 `max` 여도) */
SW_TEST_CASE( ControlGroupTest, ProcessorParentQuotaWins )
{
    FakeKernelFiles files;
    files._listFile = { { "/sys/fs/cgroup/a/b/cpu.max", "max 100000\n" }, { "/sys/fs/cgroup/a/cpu.max", "300000 100000\n" }, { "/sys/fs/cgroup/cpu.max", "800000 100000\n" } };
    const optional<uint32> processorCount = ProcessTestAccess::findControlGroupProcessorLimit( "0::/a/b\n", files.makeReader() );
    SW_EXPECT_TRUE( processorCount.has_value() && *processorCount == 3u );
}

/**
 * @brief [ControlGroupTest] v1 cpu 줄(`cpu,cpuacct`)은 `cpu.cfs_quota_us` · `cpu.cfs_period_us` 를 읽고, 몫 -1 은 제한 없음이다
 * @details `cpuset` 컨트롤러 줄은 cpu 줄이 아니다(목록의 이름이 꼭 같아야 한다).
 */
SW_TEST_CASE( ControlGroupTest, ProcessorVersionOneReadsCfsFiles )
{
    FakeKernelFiles files;
    files._listFile = { { "/sys/fs/cgroup/cpu/cpu.cfs_quota_us", "250000\n" }, { "/sys/fs/cgroup/cpu/cpu.cfs_period_us", "100000\n" } };
    const optional<uint32> processorCount = ProcessTestAccess::findControlGroupProcessorLimit( "0::/docker/abc\n3:cpuset:/docker/abc\n7:cpu,cpuacct:/docker/abc\n", files.makeReader() );
    SW_EXPECT_TRUE( processorCount.has_value() && *processorCount == 3u );
    SW_EXPECT_EQUAL( string( "/sys/fs/cgroup/cpu/docker/abc/cpu.cfs_quota_us" ), files._listAsked.front() );

    FakeKernelFiles unlimited;
    unlimited._listFile = { { "/sys/fs/cgroup/cpu/cpu.cfs_quota_us", "-1\n" }, { "/sys/fs/cgroup/cpu/cpu.cfs_period_us", "100000\n" } };
    SW_EXPECT_FALSE( ProcessTestAccess::findControlGroupProcessorLimit( "7:cpu,cpuacct:/\n", unlimited.makeReader() ).has_value() );
}

/** @brief [ControlGroupTest] 이 프로세스가 쓸 수 있는 프로세서는 몫이 걸려도 하나 이상이다 */
SW_TEST_CASE( ControlGroupTest, UsableProcessorCountIsAtLeastOne )
{
    SW_EXPECT_TRUE( Process::getUsableProcessorCount() >= 1u );
}

SW_TEST_FILE_END()
