/**
 * @file TestEditorNaming.cpp
 * @brief 에디터 새 이름 고르기(`EditorNaming`)가 긴 밑 이름에서도 번호를 바꿔 끝나는지 봅니다.
 */
#include "pch.h"

#include "Core/Container/vector.h"

#include "Editor/Common/Workspace/EditorNaming.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorNaming )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorNamingTest] 고정 버퍼보다 긴 밑 이름도 번호마다 다른 후보를 낸다.
 * @details 결함이면 후보를 고정 버퍼에서 잘라 끝에 "..." 를 붙여, 번호가 잘린 꼬리에 가려 후보가 늘 같았다. 두 번째 복제부터 찾기가 끝나지 않았다.
 */
SW_TEST_CASE( EditorNamingTest, LongBaseNameStillFindsFreeNumber )
{
    const string   base( 200, 'a' );
    vector<string> listTaken;
    const auto     isTaken = [&listTaken]( string_view candidate )
    {
        for ( const string& taken : listTaken )
        {
            if ( string_view{ taken } == candidate )
                return true;
        }
        return false;
    };
    for ( uint32 copyIndex = 0; copyIndex < 3; ++copyIndex )
    {
        listTaken.push_back( EditorNaming::makeUnique( base, "_", isTaken ) );
    }
    string third{ base };
    third += "_3";
    SW_EXPECT_TRUE( listTaken[0] == base );
    SW_EXPECT_TRUE( listTaken[2] == third );

    listTaken.clear();
    listTaken.push_back( EditorNaming::makeNumbered( base, "", 1, isTaken ) );
    string second{ base };
    second += "2";
    SW_EXPECT_TRUE( EditorNaming::makeNumbered( base, "", 1, isTaken ) == second );
}

SW_TEST_FILE_END()
