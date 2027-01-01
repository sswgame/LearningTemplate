// DevStateTextTest — 개발 구성 칸의 값 글: 개발 전용 형식의 컨테이너 · optional · unique_ptr 를 원소의 칸까지 걷고, 남의 값을 가리키는 포인터는 형식만 적고, 줄 상한에서 끊는다(nogpu).
#include "pch.h"

#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/World/Interface/DevStateText.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

namespace sw
{
    /** @brief 담기는 값 — 선언 없는 멤버도 개발 전용 형식이면 칸이다. */
    REFLECT( DevReflect )
    struct DevStateTextTestEntry
    {
        REFLECT_BODY( DevReflect );

        int32 _count{ 0 };
    };

    /** @brief 담는 꼴마다 멤버 하나입니다. */
    REFLECT( DevReflect )
    struct DevStateTextTestOwner
    {
        REFLECT_BODY( DevReflect );

        vector<DevStateTextTestEntry>     _listEntry{};
        optional<DevStateTextTestEntry>   _chosen{};
        unique_ptr<DevStateTextTestEntry> _pOwned{};
        const int32*                      _pBorrowed{ nullptr };
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestDevStateText )

using namespace sw;

namespace
{
    /** @brief @p owner 의 개발 구성 칸 @p pName 의 글입니다. 칸이 없으면 "(missing)" 입니다. */
    string formatOwnerProperty( const DevStateTextTestOwner& owner, const utf8* pName )
    {
        const TypeInfo* const pType = test::ReflectedFieldRead::findTypeInfo<DevStateTextTestOwner>();
        if ( pType == nullptr )
            return string( "(missing)" );
        vector<const PropertyInfo*> listProperty;
        DevStateText::collectProperties( *pType, listProperty );
        for ( const PropertyInfo* pProp : listProperty )
        {
            if ( pProp->_name == hashed_string( pName ) )
                return DevStateText::formatProperty( *pProp, &owner );
        }
        return string( "(missing)" );
    }
} // namespace

/**
 * @brief [DevStateTextTest] 담는 형식은 개수를 먼저 적고 담은 값을 칸까지 걷는다. 빈 담는 형식은 개수 0 이고 남의 값을 가리키는 포인터는 형식 이름이다
 * @details 변이: 값 형식 묶음을 읽지 않으면 담는 형식 셋이 모두 `<형식>` 으로만 보여 저장이 어긋난 값을 화면에서 찾지 못한다.
 */
SW_TEST_CASE( DevStateTextTest, HoldersAreWalkedToTheirElementMembers )
{
    DevStateTextTestOwner owner{};
    owner._listEntry.resize( 2 );
    owner._listEntry[1]._count = 42;
    owner._pOwned              = make_unique<DevStateTextTestEntry>();
    owner._pOwned->_count      = 7;

    const string listText = formatOwnerProperty( owner, "_listEntry" );
    SW_EXPECT_TRUE( listText.find( "[2]" ) == 0 );
    SW_EXPECT_TRUE( listText.find( "[1] = " ) != string::npos );
    SW_EXPECT_TRUE( listText.find( "_count = 42" ) != string::npos );
    SW_EXPECT_TRUE( formatOwnerProperty( owner, "_pOwned" ).find( "_count = 7" ) != string::npos );
    SW_EXPECT_EQUAL( string( "[0]" ), formatOwnerProperty( owner, "_chosen" ) );
    SW_EXPECT_TRUE( formatOwnerProperty( owner, "_pBorrowed" ).find( "<" ) == 0 );
}

/** @brief [DevStateTextTest] 칸 하나의 줄 수는 `gv_devStateMaxLines` 에서 끊기고, 끊었다고 적는다 */
SW_TEST_CASE( DevStateTextTest, LongValuesStopAtTheLineLimit )
{
    GlobalVariableInfo* const pInfo = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_devStateMaxLines" );
    SW_REQUIRE_NOT_NULL( pInfo );
    const test::ScopedGlobalVariableValue lineLimit{ *pInfo, "4" };
    SW_REQUIRE_TRUE( lineLimit.isApplied() );

    DevStateTextTestOwner owner{};
    owner._listEntry.resize( 100 );
    const string text = formatOwnerProperty( owner, "_listEntry" );
    SW_EXPECT_TRUE( text.find( "[100]" ) == 0 );
    SW_EXPECT_TRUE( text.find( "gv_devStateMaxLines" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "[2] = " ) == string::npos ); // 원소마다 두 줄이라 상한 4 는 원소 둘이다
}

SW_TEST_FILE_END()

#include "TestDevStateText.cpp.gen.inl"
