// ControlGroupMemoryLimit — `/proc/self/cgroup` 줄로 그룹을 고르고 한도 파일을 위로 올라가며 읽는 판정(가짜 파일로 Windows 에서도 돈다).
#include "pch.h"

#include "Engine/UserSettings/ControlGroupMemoryLimit.h"

#include "Framework/TestCaseRegistration.h"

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

        ControlGroupMemoryLimit::ReadFileFunction makeReader()
        {
            return [this]( string_view path, string& outText )
            {
                _listAsked.push_back( string( path ) );
                for ( const FakeKernelFile& file : _listFile )
                {
                    if ( file._path == path )
                    {
                        outText = file._text;
                        return true;
                    }
                }
                return false;
            };
        }
    };
} // namespace

/**
 * @brief [ControlGroupMemoryLimitTest] v2 는 제 그룹부터 뿌리까지 `memory.max` 를 읽어 가장 작은 값을 고르고, `max` 는 한도 없음이다
 * @details 부모 그룹 한도도 이 프로세스에 걸린다 — 제 그룹이 `max` 여도 부모의 1 GB 가 한도다.
 */
SW_TEST_CASE( ControlGroupMemoryLimitTest, VersionTwoTakesSmallestUpward )
{
    FakeKernelFiles files;
    files._listFile = { { "/sys/fs/cgroup/user.slice/app.scope/memory.max", "max\n" }, { "/sys/fs/cgroup/user.slice/memory.max", "1073741824\n" } };
    const optional<uint64> bytes = ControlGroupMemoryLimit::findSmallestLimit( "0::/user.slice/app.scope\n", files.makeReader() );
    SW_EXPECT_TRUE( bytes.has_value() && *bytes == uint64{ 1073741824 } );
    SW_EXPECT_EQUAL( size_t{ 3 }, files._listAsked.size() ); // 제 그룹 · 부모 · 마운트 뿌리
    SW_EXPECT_EQUAL( string( "/sys/fs/cgroup/memory.max" ), files._listAsked.back() );
}

/**
 * @brief [ControlGroupMemoryLimitTest] v1 memory 줄은 v2 줄보다 앞서고, 도커 v1 처럼 그룹 폴더가 없으면 마운트 뿌리의 한도를 읽는다
 * @details 두 판이 섞인 구성(systemd hybrid)은 `0::` 줄이 함께 있어도 memory 컨트롤러가 v1 에 붙어 있다. 쉼표로 묶인 컨트롤러 목록도 가른다.
 */
SW_TEST_CASE( ControlGroupMemoryLimitTest, VersionOneLineWinsAndFallsToMountRoot )
{
    FakeKernelFiles files;
    files._listFile = { { "/sys/fs/cgroup/memory/memory.limit_in_bytes", "536870912\n" } };
    const optional<uint64> bytes = ControlGroupMemoryLimit::findSmallestLimit( "0::/docker/abc\n7:cpu,cpuacct:/docker/abc\n4:blkio,memory:/docker/abc\n", files.makeReader() );
    SW_EXPECT_TRUE( bytes.has_value() && *bytes == uint64{ 536870912 } );
    SW_EXPECT_EQUAL( string( "/sys/fs/cgroup/memory/docker/abc/memory.limit_in_bytes" ), files._listAsked.front() );
}

/** @brief [ControlGroupMemoryLimitTest] memory 그룹 줄이 없거나 한도 파일을 하나도 못 읽으면 한도 없음이다 */
SW_TEST_CASE( ControlGroupMemoryLimitTest, NoGroupOrNoFileMeansNoLimit )
{
    FakeKernelFiles files;
    SW_EXPECT_FALSE( ControlGroupMemoryLimit::findSmallestLimit( "4:cpuset:/a\nbroken line\n", files.makeReader() ).has_value() );
    SW_EXPECT_TRUE( files._listAsked.empty() );
    SW_EXPECT_FALSE( ControlGroupMemoryLimit::findSmallestLimit( "", files.makeReader() ).has_value() );
    SW_EXPECT_FALSE( ControlGroupMemoryLimit::findSmallestLimit( "0::/\n", files.makeReader() ).has_value() );
    SW_EXPECT_EQUAL( size_t{ 1 }, files._listAsked.size() ); // `/` 그룹은 마운트 뿌리 하나다
}
