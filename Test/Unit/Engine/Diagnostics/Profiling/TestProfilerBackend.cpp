// ProfilerBackendTest: 지점 이름 저장소와 태스크 프로파일 훅(외부 출력이 없으면 구간을 열지 않는다, nogpu).
#include "pch.h"

#include "Core/Task/TaskProfileHook.h"

#include "Engine/Diagnostics/Profiling/ProfileNameArena.h"
#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct ProfileNameArenaTestAccess @brief `ProfileNameArena` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ProfileNameArenaTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) getUsedBytes( Object& self, Args&&... args )
        {
            return self.getUsedBytes( std::forward<Args>( args )... );
        }
    };

    /** @struct ProfilerBackendTestAccess @brief `ProfilerBackend` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ProfilerBackendTestAccess
    {
        static ProfilerBackend::ActiveBackendSuspension suspendActiveBackend() { return ProfilerBackend::suspendActiveBackend(); }
#if SW_PROFILER_BACKEND_COMPILED
        static const TaskProfileHook* getTaskProfileHook() { return ProfilerBackend::getTaskProfileHook(); }
#endif
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestProfilerBackend )

using namespace sw;

/**
 * @brief [ProfilerBackendTest] 지점 문자열 셋(이름 · 함수 · 파일) 가운데 하나라도 자리가 없으면 아무것도 담지 않는다
 * @details 지점 등록(`registerZoneSite`)이 이 길을 쓴다. 이름만 담기고 함수 · 파일 칸이 nullptr 인 지점이 나오면 뷰어가 그것을 문자열로 읽는다.
 */
SW_TEST_CASE( ProfilerBackendTest, NameArenaInternsAllOrNothing )
{
    ProfileNameArena<16> arena;
    const utf8* const fits[] = { "Zone", "Fn", nullptr };
    const utf8*       outArray[3]{};
    SW_REQUIRE_TRUE( arena.internAll( fits, outArray ) );
    SW_EXPECT_TRUE( outArray[0] != nullptr && outArray[1] != nullptr && outArray[2] != nullptr );
    SW_EXPECT_TRUE_MSG( outArray[2] != nullptr && outArray[2][0] == '\0', "nullptr text is stored as an empty string" );
    const uint32 usedBytes = ProfileNameArenaTestAccess::getUsedBytes( arena );

    const utf8* const tooLongArray[] = { "Zone", "NewFunction", "File.cpp" };
    const utf8*       rejectedArray[3]{};
    SW_EXPECT_FALSE( arena.internAll( tooLongArray, rejectedArray ) );
    SW_EXPECT_EQUAL( usedBytes, ProfileNameArenaTestAccess::getUsedBytes( arena ) );
    SW_EXPECT_TRUE( arena.intern( "Fn" ) == outArray[1] );
}

#if SW_PROFILER_BACKEND_COMPILED
/**
 * @brief [ProfilerBackendTest] 태스크 훅은 함수 한 쌍을 다 갖고, 활성 출력이 없는 동안에는 구간을 열지 않는다(연 출력이 nullptr — 닫을 것이 없다)
 * @details `TaskProfileHook::bind` 에 꽂는 그 훅이다. 테스트가 도는 동안 켜져 있던 출력은 범위 동안 떼어 두고 되돌린다.
 */
SW_TEST_CASE( ProfilerBackendTest, TaskHookOpensNoZoneWithoutAnActiveBackend )
{
    const TaskProfileHook* pHook = ProfilerBackendTestAccess::getTaskProfileHook();
    SW_REQUIRE_NOT_NULL( pHook );
    SW_REQUIRE_TRUE( pHook->_pBeginZone != nullptr && pHook->_pEndZone != nullptr );

    TaskProfileZone zone{};
    {
        const ProfilerBackend::ActiveBackendSuspension suspension = ProfilerBackendTestAccess::suspendActiveBackend();
        SW_EXPECT_NULL( ProfilerBackend::getActiveBackend() );
        zone = pHook->_pBeginZone( "ProfilerBackendTest.Task", TaskProfileZoneType::Execute );
    }
    SW_EXPECT_TRUE( zone._pContext == nullptr );
}

#endif
SW_TEST_FILE_END()
