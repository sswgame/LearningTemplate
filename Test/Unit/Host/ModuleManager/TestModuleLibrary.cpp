// ModuleLibraryTest — 모듈을 올리고 내리는 입구(`ModuleLibrary`)의 빈 값 · 없는 모듈 규칙. 실제 모듈을 올리는 길은 핫 리로드 · 헤드리스 시나리오가 지난다.
#include "pch.h"

#include "Framework/TestCaseRegistration.h"
#include "Host/ModuleManager/ModuleLibrary.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"

#include <type_traits>

using namespace sw;

static_assert( std::is_copy_constructible_v<ModuleLibrary> == false, "two owners would unregister and unload one module twice" );
static_assert( std::is_nothrow_move_constructible_v<ModuleLibrary>, "containers move the owner on growth" );

/** @brief [ModuleLibraryTest] 모듈 폴더에 없는 모듈은 로그 없이 빈 값이고 타입을 올리지 않는다(없어도 되는 모듈은 부르는 쪽이 정한다) */
SW_TEST_CASE( ModuleLibraryTest, MissingModuleLoadsNothing )
{
    ModuleLibrary module = ModuleLibrary::load( "sw_no_such_module_for_test" );
    SW_EXPECT_FALSE( module.isValid() );
    SW_EXPECT_FALSE( module.isEveryTypeRegistered() );
    SW_EXPECT_FALSE( ModuleLibrary::open( "sw_no_such_module_for_test", AbsolutePath{} ).isValid() );
}

/** @brief [ModuleLibraryTest] 빈 값의 등록 · 해제 · 내리기 · 넘기기는 아무것도 하지 않고, 옮긴 앞 값은 빈다 */
SW_TEST_CASE( ModuleLibraryTest, EmptyValueDoesNothing )
{
    ModuleLibrary module;
    SW_EXPECT_FALSE( module.registerTypes() );
    SW_EXPECT_FALSE( module.isEveryTypeRegistered() );
    module.unregisterTypes();
    module.unload();
    SW_EXPECT_FALSE( module.releaseLibrary().isValid() );

    ModuleLibrary moved = std::move( module );
    SW_EXPECT_FALSE( moved.isValid() );
    SW_EXPECT_TRUE( moved.getName().empty() );
    SW_EXPECT_FALSE( moved.getView().isValid() );
}
