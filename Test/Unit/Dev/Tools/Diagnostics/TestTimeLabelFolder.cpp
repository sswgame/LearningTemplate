// TimeLabelFolderTest — 시각 이름 폴더의 차례(Dev/Tools/Diagnostics/TimeLabelFolder.h).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Dev/Tools/Diagnostics/TimeLabelFolder.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTimeLabelFolder )

using namespace sw;

/**
 * @brief [TimeLabelFolderTest] 가장 최근 폴더는 같은 초의 꼬리 번호를 수로 견준다 — 꼬리 없는 이름이 `-2` 앞, `-10` 이 `-9` 뒤, 다음 초가 모두의 뒤다
 * @details 변이: 이름을 글자 순으로 견주면 `-9` 가 `-10` 보다 늦게 보여 `memory.diff` · `bugreport.goto` 가 옛 폴더를 골랐다.
 */
SW_TEST_CASE( TimeLabelFolderTest, LatestFolderComparesSuffixNumbers )
{
    const AbsolutePath root = test::TestRunner::makeScratchPath( "LatestFolder" );
    // 시간 순으로 하나씩 만든다 — 만들 때마다 방금 만든 것이 가장 최근이다
    for ( const utf8* pName : { "20261216-101010", "20261216-101010-2", "20261216-101010-9", "20261216-101010-10", "20261216-101011" } )
    {
        SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( pName ) ).has_value() );
        SW_EXPECT_EQUAL( string( pName ), string( PathUtil::getFileNamePart( TimeLabelFolder::findLatest( root ).str() ) ) );
    }
}

SW_TEST_FILE_END()
